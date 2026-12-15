// Copyright (C) 2022 Luigi Pertoldi <https://orcid.org/0000-0002-0467-2571>
//
// This program is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free Software
// Foundation, either version 3 of the License, or (at your option) any later
// version.
//
// This program is distributed in the hope that it will be useful, but WITHOUT
// ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
// FOR A PARTICULAR PURPOSE.  See the GNU General Public License for more
// details.
//
// You should have received a copy of the GNU General Public License along with
// this program.  If not, see <https://www.gnu.org/licenses/>.

#include "RMGVertexConfinement.hh"

#include <algorithm>
#include <cmath>
#include <limits>

#include "G4AutoLock.hh"
#include "G4Box.hh"
#include "G4GenericMessenger.hh"
#include "G4Orb.hh"
#include "G4PhysicalVolumeStore.hh"
#include "G4Run.hh"
#include "G4SolidStore.hh"
#include "G4Sphere.hh"
#include "G4SubtractionSolid.hh"
#include "G4Threading.hh"
#include "G4TransportationManager.hh"
#include "G4Tubs.hh"
#include "G4UnitsTable.hh"
#include "G4VPhysicalVolume.hh"
#include "Randomize.hh"

#include "RMGGeneratorUtil.hh"
#include "RMGLog.hh"
#include "RMGManager.hh"
#include "RMGNavigationTools.hh"
#include "RMGTools.hh"

G4Mutex RMGVertexConfinement::fGeometryMutex = G4MUTEX_INITIALIZER;
// state shared between threads and protected by fGeometryMutex. See .hh file for details!
RMGVertexConfinement::SampleableObjectCollection RMGVertexConfinement::fGeomVolumeSolids = {};
RMGVertexConfinement::SampleableObjectCollection RMGVertexConfinement::fExcludedGeomVolumeSolids = {};
RMGVertexConfinement::SampleableObjectCollection RMGVertexConfinement::fPhysicalVolumes = {};
RMGVertexConfinement::SampleableObjectCollection RMGVertexConfinement::fUnionVolumes = {};
std::vector<G4VSolid*> RMGVertexConfinement::fOwnedSolids = {};

std::atomic<bool> RMGVertexConfinement::fVolumesInitialized = false;

G4Mutex RMGVertexConfinement::fStatsMutex = G4MUTEX_INITIALIZER;
std::map<const RMGVertexConfinement::SampleableObject*, RMGVertexConfinement::SamplingCounters>
    RMGVertexConfinement::fMergedCounters = {};
std::chrono::nanoseconds RMGVertexConfinement::fMergedVertexGenerationTime{};

RMGVertexConfinement::SampleableObject::SampleableObject(
    G4VPhysicalVolume* physvol,
    G4RotationMatrix rot,
    G4ThreeVector trans,
    G4VSolid* sample_solid,
    bool is_native_sampleable,
    bool on_surface
)
    : rotation(rot), translation(trans), surface_sample(on_surface),
      native_sample(is_native_sampleable) {

  // at least one volume must be specified
  if (!physvol and !sample_solid)
    RMGLog::Out(RMGLog::error, "Invalid pointers given to constructor");

  this->physical_volume = physvol;
  this->sampling_solid = sample_solid;

  // should use the physical volume properties, if available
  const auto& solid = physvol ? physvol->GetLogicalVolume()->GetSolid() : sample_solid;

  // NOTE: these functions use Monte Carlo methods when the solid is complex. Also note, that
  // they are not thread-safe in all cases!
  auto cubic_volume = solid->GetCubicVolume();
  if (physvol) {
    auto no_daughters = physvol->GetLogicalVolume()->GetNoDaughters();

    // increase by one to keep positive in reverse loop.
    for (auto sample_no = no_daughters; sample_no >= 1; sample_no--) {
      const auto daughter_pv = physvol->GetLogicalVolume()->GetDaughter(sample_no - 1);
      cubic_volume -= daughter_pv->GetLogicalVolume()->GetSolid()->GetCubicVolume();
    }
  }
  this->volume = cubic_volume;
  if (physvol) this->RecalcMass(0, 0);
  this->surface = solid->GetSurfaceArea();
}

void RMGVertexConfinement::SampleableObject::RecalcMass(int z, int a) {
  if (!this->physical_volume) return;

  auto mat = this->physical_volume->GetLogicalVolume()->GetMaterial();
  double mfrac = 1.;
  if (z > 0) {
    mfrac = 0;
    for (size_t i = 0; i < mat->GetNumberOfElements(); i++) {
      auto elm = mat->GetElement(static_cast<int>(i));
      for (size_t j = 0; j < elm->GetNumberOfIsotopes(); j++) {
        auto iso = elm->GetIsotope(static_cast<int>(j));
        // NOTE: despite its name, G4Isotope::GetN() returns the number of nucleons, i.e. the
        // mass number A.
        if (iso->GetZ() == z && iso->GetN() == a) {
          mfrac += mat->GetFractionVector()[i] * elm->GetRelativeAbundanceVector()[j];
        }
      }
    }
  }
  this->mass = this->volume * mfrac * mat->GetDensity();
}

double RMGVertexConfinement::DepthProfile::Sample() const {
  switch (type) {
    case Type::kNone: return 0;

    case Type::kExponential: {
      // Inverse-CDF: X = -mean * ln(U), U ~ Uniform(0,1).
      // Guard against U=0 with a minimum positive value.
      const double u = std::max(G4UniformRand(), std::numeric_limits<double>::min());
      return -mean * std::log(u);
    }

    case Type::kTruncatedGaussian: {
      // Box-Muller transform with rejection sampling to enforce [range_lo, range_hi].
      double d = 0;
      const size_t kMaxAttempts = 10000;
      for (size_t attempt = 0; attempt < kMaxAttempts; ++attempt) {
        // Box-Muller: need u1 > 0 to avoid log(0)
        const double u1 = std::max(G4UniformRand(), std::numeric_limits<double>::min());
        const double u2 = G4UniformRand();
        const double z = std::sqrt(-2.0 * std::log(u1)) * std::cos(CLHEP::twopi * u2);
        d = mean + (sigma * z);
        if (d >= range_lo && d <= range_hi) return d;
      }
      RMGLog::Out(
          RMGLog::fatal,
          "TruncatedGaussian depth profile: exceeded ",
          kMaxAttempts,
          " rejection-sampling attempts. "
          "The range [range_lo, range_hi] lies too far in the tail of the Gaussian "
          "defined by (mean, sigma); adjust the parameters so acceptance is feasible."
      );
      return range_lo;
    }

    case Type::kUniform: {
      return range_lo + ((range_hi - range_lo) * G4UniformRand());
    }

    default: RMGLog::Out(RMGLog::error, "Unknown DepthProfile::Type, returning 0"); return 0;
  }
}

void RMGVertexConfinement::DepthProfile::Validate() const {
  switch (type) {
    case Type::kNone: return;

    case Type::kExponential:
      if (mean <= 0)
        RMGLog::Out(RMGLog::fatal, "Exponential depth profile requires a strictly positive Mean");
      return;

    case Type::kUniform:
      if (range_lo < 0) RMGLog::Out(RMGLog::fatal, "Uniform depth profile requires RangeLow >= 0");
      if (range_hi <= range_lo)
        RMGLog::Out(RMGLog::fatal, "Uniform depth profile requires RangeHigh > RangeLow");
      return;

    case Type::kTruncatedGaussian:
      if (sigma <= 0)
        RMGLog::Out(RMGLog::fatal, "TruncatedGaussian depth profile requires a strictly positive Sigma");
      if (range_lo < 0)
        RMGLog::Out(RMGLog::fatal, "TruncatedGaussian depth profile requires RangeLow >= 0");
      if (range_hi <= range_lo)
        RMGLog::Out(RMGLog::fatal, "TruncatedGaussian depth profile requires RangeHigh > RangeLow");
      return;
  }
}

void RMGVertexConfinement::SampleableObject::ApplyDepthProfile(
    G4ThreeVector& local_vertex,
    const G4VSolid* solid
) const {
  if (this->depth_profile.type == DepthProfile::Type::kNone) return;

  const G4ThreeVector normal = solid->SurfaceNormal(local_vertex);
  double depth = this->depth_profile.Sample();

  // Clamp the depth to the distance to the far boundary along the inward normal, so the
  // displaced vertex can never cross to the other side of the solid or leave it.
  const double max_depth = solid->DistanceToOut(local_vertex, -normal);
  depth = std::min(depth, max_depth);

  local_vertex -= depth * normal;
}

const RMGVertexConfinement::SampleableObject& RMGVertexConfinement::SampleableObjectCollection::SurfaceWeightedRand() const {

  if (data.empty()) [[unlikely]]
    RMGLog::OutDev(RMGLog::fatal, "Cannot sample from an empty collection");
  if (this->total_surface == 0) [[unlikely]]
    RMGLog::OutDev(RMGLog::fatal, "Cannot sample from a collection with no total weight");

  auto choice = this->total_surface * G4UniformRand();
  double w = 0;
  for (const auto& o : this->data) {
    if (choice > w and choice <= w + o.surface) return o;
    w += o.surface;
    if (w >= this->total_surface) {
      RMGLog::Out(
          RMGLog::error,
          "Sampling from collection of sampleables failed unexpectedly ",
          "(out-of-range error). Returning last object"
      );
      return this->data.back();
    }
  }
  return this->data.back();
}

const RMGVertexConfinement::SampleableObject& RMGVertexConfinement::SampleableObjectCollection::VolumeWeightedRand(
    bool weight_by_mass
) const {

  if (data.empty()) [[unlikely]]
    RMGLog::OutDev(RMGLog::fatal, "Cannot sample from an empty collection");

  const auto total_weight = weight_by_mass ? this->total_mass : this->total_volume;

  if (total_weight == 0) [[unlikely]]
    RMGLog::OutDev(RMGLog::fatal, "Cannot sample from a collection with no total weight");

  auto choice = total_weight * G4UniformRand();
  double w = 0;
  for (const auto& o : this->data) {
    const auto weight = weight_by_mass ? o.mass : o.volume;
    if (choice > w and choice <= w + weight) return o;
    w += weight;
    if (w >= total_weight) [[unlikely]] {
      RMGLog::Out(
          RMGLog::error,
          "Sampling from collection of sampleables failed unexpectedly ",
          "(out-of-range error). Returning last object"
      );
      return this->data.back();
    }
  }
  return this->data.back();
}

bool RMGVertexConfinement::SampleableObject::IsInside(const G4ThreeVector& vertex) const {
  auto navigator = G4TransportationManager::GetTransportationManager()->GetNavigatorForTracking();

  if (this->physical_volume) {
    if (navigator->LocateGlobalPointAndSetup(vertex) == this->physical_volume) return true;
  } else {
    if (this->sampling_solid->Inside(this->rotation.inverse() * vertex - this->translation))
      return true;
  }

  return false;
}

// get the intersections between the solid and an arbitrary line, defined by start and dir
std::vector<G4ThreeVector> RMGVertexConfinement::SampleableObject::GetIntersections(
    G4ThreeVector start,
    G4ThreeVector dir
) const {

  // check if the physical volume exists
  if ((not this->physical_volume) or (not this->physical_volume->GetLogicalVolume()->GetSolid()))
    RMGLog::OutDev(
        RMGLog::fatal,
        "Cannot find number of intersections for a SampleableObject ",
        "where the physical volume is not set. This probably means you are trying to "
        "generically sample a geometrical volume which instead should be natively sampled"
    );

  auto solid = this->physical_volume->GetLogicalVolume()->GetSolid();

  G4double dist = 0;
  std::vector<G4ThreeVector> intersections = {};
  G4ThreeVector int_point;

  int_point = start;
  int counter = 0;
  dist = 0;

  // Find the number of intersections between the shape and a line.
  // Uses the DistanceToIn and DistanceToOut methods to find the next intersection,
  // continually call these (depending on if we are inside or outside) until the distance
  // becomes kInfinity.

  while (dist < kInfinity) {

    dist = (counter % 2) == 0 ? solid->DistanceToIn(int_point, dir)
                              : solid->DistanceToOut(int_point, dir);

    int_point = int_point + dist * dir;

    if (dist < kInfinity) intersections.push_back(int_point);
    counter++;
  }

  if (intersections.size() % 2)
    RMGLog::OutDev(
        RMGLog::fatal,
        "Found ",
        intersections.size(),
        " intersections. However,",
        "the number should always be divisible by two."
    );

  return intersections;
}


// generate a random position and direction for the surface sampling
void RMGVertexConfinement::SampleableObject::GetDirection(G4ThreeVector& dir, G4ThreeVector& pos) const {

  if ((not this->physical_volume) or (not this->physical_volume->GetLogicalVolume()->GetSolid()))
    RMGLog::OutDev(
        RMGLog::fatal,
        "Cannot generate directions for a SampleableObject ",
        "where the physical volume is not set. This probably means you are trying to "
        "generically sample a geometrical volume which instead should be natively sampled"
    );

  // Get the center and radius of a bounding sphere around the shape
  G4double bounding_radius = physical_volume->GetLogicalVolume()->GetSolid()->GetExtent().GetExtentRadius();

  G4ThreeVector
      barycenter = physical_volume->GetLogicalVolume()->GetSolid()->GetExtent().GetExtentCenter();

  // start on z-axis, pointing down.
  pos = G4ThreeVector(0.0, 0.0, bounding_radius);
  dir = G4ThreeVector(0.0, 0.0, -1.0);

  // push in rho direction by some impact parameter
  G4double disk_phi = 2.0 * CLHEP::pi * G4UniformRand();
  G4double disk_r = sqrt(G4UniformRand()) * bounding_radius;
  pos += G4ThreeVector(cos(disk_phi) * disk_r, sin(disk_phi) * disk_r, 0);

  // now rotate pos and dir by some random direction
  G4double theta = acos((2.0 * G4UniformRand()) - 1.0);
  G4double phi = 2.0 * CLHEP::pi * G4UniformRand();

  pos.rotateY(theta);
  pos.rotateZ(phi);
  dir.rotateY(theta);
  dir.rotateZ(phi);

  // shift by the barycenter of the bounding sphere.
  pos += barycenter;
}


bool RMGVertexConfinement::SampleableObject::GenerateSurfacePoint(
    G4ThreeVector& vertex,
    size_t max_attempts,
    size_t max_intersections
) const {

  size_t calls = 0;
  G4ThreeVector dir;
  G4ThreeVector pos;

  while (calls < max_attempts) {

    // chose a random line
    this->GetDirection(dir, pos);

    // find the intersections
    std::vector<G4ThreeVector> intersections = this->GetIntersections(pos, dir);

    if (intersections.empty()) continue;

    // The surface sampling algorithm returns N intersections.
    // We have to select one, to keep independence of the sampled points
    // and weight by the number of intersections.

    auto random_int = static_cast<size_t>(max_intersections * G4UniformRand());

    if (random_int <= intersections.size() - 1) {

      vertex = intersections[random_int];
      return true;
    } else if (max_intersections < intersections.size()) {
      RMGLog::Out(
          RMGLog::error,
          "Exceeded maximum number of allowed line intersections (",
          intersections.size(),
          " > ",
          max_intersections,
          "), adjust your value for macro command "
          "/RMG/Generator/Confinement/SurfaceSampleMaxIntersections. Returning dummy vertex"
      );
      return false;
    }
    calls++;
  }
  RMGLog::Out(
      RMGLog::error,
      "Exceeded maximum number of allowed iterations (",
      max_attempts,
      "), check that your surfaces are efficiently ",
      "sampleable and try, eventually, to increase the threshold through the dedicated ",
      "macro command /RMG/Generator/Confinement/MaxSamplingTrials. Returning dummy vertex"
  );

  return false;
}


bool RMGVertexConfinement::SampleableObject::Sample(
    G4ThreeVector& vertex,
    size_t max_attempts,
    bool force_containment_check,
    SamplingCounters& counters
) const {

  if (this->physical_volume) {
    RMGLog::OutFormatDev(
        RMGLog::debug_event,
        "Chosen random volume: '{}[{}]'",
        this->physical_volume->GetName(),
        this->physical_volume->GetCopyNo()
    );
  } else {
    RMGLog::OutFormatDev(
        RMGLog::debug_event,
        "Chosen random volume: '{}'",
        this->sampling_solid->GetName()
    );
  }
  RMGLog::OutDev(RMGLog::debug_event, "Maximum attempts to find a good vertex: ", max_attempts);

  size_t calls = 0;
  counters.n_drawn++;

  // possible sampling strategies
  // 1) native sampling
  // 2) volume sampling with containment check
  // 3) general surface sampling

  if (this->native_sample) {
    auto local_vertex = RMGGeneratorUtil::rand(this->sampling_solid, this->surface_sample);

    // Displace inward from the surface when a depth profile is configured.
    if (this->surface_sample) this->ApplyDepthProfile(local_vertex, this->sampling_solid);

    vertex = this->translation + this->rotation * local_vertex;
    RMGLog::OutDev(RMGLog::debug_event, "Generated vertex: ", vertex / CLHEP::cm, " cm");
    if (force_containment_check && !this->IsInside(vertex)) {

      RMGLog::OutDev(
          RMGLog::error,
          "Generated vertex not inside sampling volumes (forced containment check): ",
          vertex / CLHEP::cm,
          " cm"
      );
    }
  } else if (this->surface_sample) {
    bool success = this->GenerateSurfacePoint(vertex, max_attempts, this->max_num_intersections);
    if (not success) return false;

    // Displace inward from the surface when a depth profile is configured.
    // At this point `vertex` is still in the solid's local coordinate system.
    this->ApplyDepthProfile(vertex, this->physical_volume->GetLogicalVolume()->GetSolid());

    vertex = this->translation + this->rotation * vertex;

    if (force_containment_check && !this->IsInside(vertex)) {
      auto local_pos = this->rotation.inverse() * vertex - this->translation;
      auto vol_type = this->physical_volume->GetLogicalVolume()->GetSolid()->Inside(local_pos);
      RMGLog::OutDev(
          RMGLog::error,
          "Generated vertex not inside sampling volumes (forced containment check): ",
          vertex / CLHEP::cm,
          " cm (",
          magic_enum::enum_name<EInside>(vol_type),
          ")"
      );
    }
  } else {
    vertex = this->translation + this->rotation * RMGGeneratorUtil::rand(this->sampling_solid, false);

    while (!this->IsInside(vertex) and calls++ < max_attempts) {
      counters.n_drawn++;
      vertex = this->translation +
               this->rotation * RMGGeneratorUtil::rand(this->sampling_solid, false);
      RMGLog::OutDev(RMGLog::debug_event, "Vertex was not inside, new vertex: ", vertex / CLHEP::cm, " cm");
    }
    if (calls >= max_attempts) {
      RMGLog::Out(
          RMGLog::error,
          "Exceeded maximum number of allowed iterations (",
          max_attempts,
          "), check that your volumes are efficiently ",
          "sampleable and try, eventually, to increase the threshold through the dedicated ",
          "macro command. Returning dummy vertex"
      );
      return false;
    }
  }

  RMGLog::OutDev(
      RMGLog::debug_event,
      "Found good vertex ",
      vertex / CLHEP::cm,
      " cm",
      " after ",
      calls,
      " iterations, returning"
  );
  counters.n_inside++;
  return true;
}

void RMGVertexConfinement::SamplingCounters::Accept(const G4ThreeVector& vertex, bool lookup_density) {
  n_accepted++;
  if (!lookup_density) return;

  auto navigator = G4TransportationManager::GetTransportationManager()->GetNavigatorForTracking();
  auto physvol = navigator->LocateGlobalPointAndSetup(vertex);
  auto rho = physvol ? physvol->GetLogicalVolume()->GetMaterial()->GetDensity() : 0;
  rho_sum += rho;
  rho2_sum += rho * rho;
}

bool RMGVertexConfinement::SampleableObjectCollection::IsInside(const G4ThreeVector& vertex) const {
  return std::ranges::any_of(data, [&vertex](const auto& o) { return o.IsInside(vertex); });
}


template<typename... Args>
void RMGVertexConfinement::SampleableObjectCollection::emplace_back(Args&&... args) {

  this->data.emplace_back(std::forward<Args>(args)...);
}

void RMGVertexConfinement::SampleableObjectCollection::recalc_total(
    bool weigh_by_mass,
    int mass_isotope_z,
    int mass_isotope_a
) {

  this->total_volume = 0;
  this->total_mass = 0;
  this->total_surface = 0;

  for (auto& v : this->data) {
    this->total_volume += v.volume;
    if (v.volume <= 0) {
      RMGLog::Out(
          RMGLog::error,
          "One of the sampled solids has no volume attribute, ",
          "will not add it to the total volume of the collection. ",
          "this will affect sampling from multiple solids."
      );
    }

    v.RecalcMass(mass_isotope_z, mass_isotope_a);
    this->total_mass += v.mass;
    if (v.mass <= 0 && weigh_by_mass) {
      RMGLog::Out(
          RMGLog::fatal,
          "One of the sampled solids has no mass attribute, ",
          "will not add it to the total mass of the collection. ",
          "this will affect sampling from multiple solids."
      );
    }

    this->total_surface += v.surface;
    if (v.surface <= 0) {
      RMGLog::Out(
          RMGLog::error,
          "One of the sampled solids has no surface attribute, ",
          "will not add it to the total surface of the collection. ",
          "this will affect sampling from multiple solids."
      );
    }
  }
}

/* ========================================================================================== */

RMGVertexConfinement::RMGVertexConfinement() : RMGVVertexGenerator("VolumeConfinement") {

  RMGLog::OutFormat(RMGLog::detail, "Create RMGVertexConfinment object");
  this->DefineCommands();
}

void RMGVertexConfinement::InitializePhysicalVolumes() {

  if (!fPhysicalVolumes.empty() or fPhysicalVolumeNameRegexes.empty()) return;

  // scan all search patterns provided by the user
  for (size_t i = 0; i < fPhysicalVolumeNameRegexes.size(); ++i) {
    // scan the volume store for matches
    auto matchingVolumes = RMGNavigationTools::FindPhysicalVolume(
        fPhysicalVolumeNameRegexes.at(i),
        fPhysicalVolumeCopyNrRegexes.at(i)
    );
    // insert all matches in our collection
    for (auto volume : matchingVolumes) {
      // do not specify a bounding solid at this stage
      fPhysicalVolumes.emplace_back(volume, G4RotationMatrix(), G4ThreeVector(), nullptr);

      RMGLog::OutFormat(
          RMGLog::detail,
          " · '{}[{}]', volume = {}",
          volume->GetName(),
          volume->GetCopyNo(),
          std::string(G4BestUnit(fPhysicalVolumes.data.back().volume, "Volume"))
      );
    }
  }

  if (!fPhysicalVolumeNameRegexes.empty() and fPhysicalVolumes.empty()) {
    RMGLog::Out(RMGLog::error, "No physical volumes names found matching any of the specified patterns");
    return;
  }

  RMGLog::Out(
      RMGLog::detail,
      "Will sample points in the ",
      fOnSurface ? "surface" : "bulk",
      " of physical volumes"
  );

  auto world_volume = G4TransportationManager::GetTransportationManager()
                          ->GetNavigatorForTracking()
                          ->GetWorldVolume();
  if (!world_volume) RMGLog::Out(RMGLog::fatal, "World volume not defined");

  // now inspect the solids the physical volumes refer to and configure the
  // appropriate sampling strategy, i.e. setting the sampling solid and
  // containment check flag
  std::vector<SampleableObject> new_obj_from_inspection;
  for (auto&& el : fPhysicalVolumes.data) {

    RMGLog::OutFormatDev(RMGLog::debug, "Inspecting volume '{}'", el.physical_volume->GetName());

    // warning if world volume is selected
    if (el.physical_volume == world_volume) {
      RMGLog::Out(RMGLog::warning, "Do you really want to sample from the world volume?");
    }

    auto log_vol = el.physical_volume->GetLogicalVolume();
    auto solid = log_vol->GetSolid();
    auto solid_type = log_vol->GetSolid()->GetEntityType();

    // if the solid is simple one can avoid using bounding volumes for
    // sampling.  Both volume and native surface sampling are available

    if (RMGGeneratorUtil::IsSampleable(solid_type)) {
      RMGLog::OutDev(RMGLog::debug, "Is sampleable natively (no bounding boxes)");
      el.sampling_solid = solid;
      // if there are no daughters one can avoid doing containment checks
      if (log_vol->GetNoDaughters() > 0) {
        RMGLog::OutDev(RMGLog::debug, "Has daughters, containment check needed");

        // surface sampling still works for solids with daughters natively
        el.native_sample = fOnSurface;
        if (fOnSurface)
          RMGLog::OutDev(
              RMGLog::summary,
              "Surface sampling is on the outside of the mother volume "
              "for volumes with daughters."
          );
      } else {
        RMGLog::OutDev(RMGLog::debug, "Has no daughters, no containment check needed");
        el.native_sample = true;
      }
      el.surface_sample = fOnSurface;
      el.max_num_intersections = fSurfaceSampleMaxIntersections;
    }
    // if it's not sampleable, cannot perform native surface sampling
    else if (fOnSurface) {

      if (log_vol->GetNoDaughters() > 0)
        RMGLog::OutDev(
            RMGLog::warning,
            "Surface sampling is on the outside of the mother volume for volumes with daughters."
        );

      RMGLog::Out(
          RMGLog::debug,
          "Physical volume '",
          el.physical_volume->GetName(),
          "' does not satisfy requirements for native surface sampling so resort to general "
          "surface sampler"
      );

      el.native_sample = false;
      el.surface_sample = true;
      el.max_num_intersections = fSurfaceSampleMaxIntersections;
    }
    // if we have a subtraction solid and the first one is supported for
    // sampling, use it but check for containment
    else if (
        solid_type == "G4SubtractionSolid" and
        RMGGeneratorUtil::IsSampleable(solid->GetConstituentSolid(0)->GetEntityType())
    ) {
      RMGLog::OutDev(
          RMGLog::debug,
          "Is a subtraction solid, sampling from constituent solid with containment check"
      );
      el.sampling_solid = solid->GetConstituentSolid(0);
      el.native_sample = false;
      el.surface_sample = false;
    }
    // use bounding solid for all other cases
    else {
      RMGLog::OutDev(
          RMGLog::debug,
          "Is not sampleable natively, need a bounding box with ",
          "containment check"
      );
      el.native_sample = false;
      el.surface_sample = false;
      // to get a guaranteed bounding solid we rely on G4VSolid::BoundingLimits()
      // the function, implemented for each G4 solid, calculates the dimensions
      // of a bounding box. NOTE: it's possible to obtain a radius through
      // G4VSolid::GetExtent::GetExtentRadius(), but it's always computed as
      // sqrt(dX^2 + dY^2 + dZ^2) / 2, i.e. the smallest sphere containing the
      // bounding box. Such a sphere is always less efficient than the box!

      G4ThreeVector lim_min, lim_max;
      // NOTE: do not call G4VSolid::BoundingLimits() multiple times, the
      // function does not cache the result!
      solid->BoundingLimits(lim_min, lim_max);

      RMGLog::OutDev(RMGLog::debug, "Bounding box coordinates: min = ", lim_min, ", max = ", lim_max);

      // the origin of the local coordinates of the non-sampleable solid is not necessarily at
      // its barycenter. However, the coordinate origin of a G4Box is always its barycenter.
      double bb_x = std::max(std::abs(lim_max.getX()), std::abs(lim_min.getX()));
      double bb_y = std::max(std::abs(lim_max.getY()), std::abs(lim_min.getY()));
      double bb_z = std::max(std::abs(lim_max.getZ()), std::abs(lim_min.getZ()));

      el.sampling_solid = new G4Box(
          el.physical_volume->GetName() + "/RMGVertexConfinement::fBoundingBox",
          bb_x,
          bb_y,
          bb_z
      );
      fOwnedSolids.push_back(el.sampling_solid);
    } // sampling_solid and native_sample and surface_sample must hold a valid value at this point

    if (el.surface_sample && !el.native_sample && el.max_num_intersections < 2) {
      RMGLog::Out(
          RMGLog::fatal,
          "for generic surface sampling SurfaceSampleMaxIntersections, the maximum number of "
          "lines a line can intersect with the surface must be set with "
          "/RMG/Generator/Confinement/SurfaceSampleMaxIntersections. ",
          "Note: this can be an overestimate."
      );
    }

    // Propagate global depth profile configuration to this volume.
    el.depth_profile = fDepthProfile;

    // determine solid transformation w.r.t. world volume reference

    // found paths to the mother volume.
    auto trees = RMGNavigationTools::FindGlobalPositions(el.physical_volume);

    // assign first found transformation to current sampling solid
    el.rotation = trees[0].vol_global_rotation;
    el.translation = trees[0].vol_global_translation;

    // we found more than one path to the mother volume. Append them to the list of sampling
    // solids separately.
    for (size_t i = 1; i < trees.size(); ++i) {
      const auto& v = trees.at(i);
      new_obj_from_inspection.emplace_back(
          el.physical_volume,
          v.vol_global_rotation,
          v.vol_global_translation,
          el.sampling_solid,
          el.native_sample,
          el.surface_sample
      );
      new_obj_from_inspection.back().depth_profile = el.depth_profile;
    }
  }

  // finally add all newly found sampling solids (this os not done directly above as this
  // invalidates old iterators).
  for (const auto& s : new_obj_from_inspection) { fPhysicalVolumes.emplace_back(s); }

  // calculate the total volume/surface/mass.
  fPhysicalVolumes.recalc_total(fWeightByMass, fWeightByMassIsotopeZ, fWeightByMassIsotopeA);

  if (!fWeightByMass) {
    RMGLog::OutFormat(
        RMGLog::detail,
        "Sampling from {} physical volumes, volume = {}",
        fPhysicalVolumes.size(),
        std::string(G4BestUnit(fPhysicalVolumes.total_volume, "Volume"))
    );
  } else {
    RMGLog::OutFormat(
        RMGLog::detail,
        "Sampling from {} physical volumes, mass = {}",
        fPhysicalVolumes.size(),
        std::string(G4BestUnit(fPhysicalVolumes.total_mass, "Mass"))
    );
  }
  if (fWeightByMass && fOnSurface) {
    RMGLog::Out(RMGLog::fatal, "cannot sample from surface while weighting by mass");
  }
}

void RMGVertexConfinement::InitializeGeometricalVolumes(bool use_excluded_volumes) {

  // Select the appropriate containers based on the option

  auto& volume_solids = use_excluded_volumes ? fExcludedGeomVolumeSolids : fGeomVolumeSolids;
  const auto& volume_data = use_excluded_volumes ? fExcludedGeomVolumeData : fGeomVolumeData;

  // If collections are not empty, assume initialization to be already done and skip
  if (!volume_solids.empty() || volume_data.empty()) return;

  // Initialize volumes based on the data
  for (const auto& d : volume_data) {
    G4VSolid* solid = nullptr;
    if (d.solid_type == GeometricalSolidType::kSphere) {
      solid = new G4Sphere(
          "RMGVertexConfinement::SamplingShape::Sphere/" + std::to_string(volume_solids.size() + 1),
          d.sphere_inner_radius,
          d.sphere_outer_radius,
          0,
          CLHEP::twopi,
          0,
          CLHEP::pi
      );
    } else if (d.solid_type == GeometricalSolidType::kCylinder) {
      solid = new G4Tubs(
          "RMGVertexConfinement::SamplingShape::Cylinder/" + std::to_string(volume_solids.size() + 1),
          d.cylinder_inner_radius,
          d.cylinder_outer_radius,
          0.5 * d.cylinder_height,
          d.cylinder_starting_angle,
          d.cylinder_spanning_angle
      );
    } else if (d.solid_type == GeometricalSolidType::kBox) {
      solid = new G4Box(
          "RMGVertexConfinement::SamplingShape::Box/" + std::to_string(volume_solids.size() + 1),
          0.5 * d.box_x_length,
          0.5 * d.box_y_length,
          0.5 * d.box_z_length
      );
    }

    if (solid) {
      fOwnedSolids.push_back(solid);
      volume_solids.emplace_back(nullptr, G4RotationMatrix(), d.volume_center, solid);
    } else {
      RMGLog::OutFormat(
          RMGLog::error,
          "Geometrical solid '{}' not known! (Implement me?)",
          magic_enum::enum_name<GeometricalSolidType>(d.solid_type)
      );
    }

    volume_solids.back().native_sample = true;
    volume_solids.back().surface_sample = fOnSurface;
    volume_solids.back().depth_profile = fDepthProfile;

    RMGLog::OutFormat(
        RMGLog::detail,
        "Added geometrical solid of type '{}' with volume = {} and surface = {}",
        use_excluded_volumes ? "(excluded) " : " ",
        volume_solids.back().sampling_solid->GetEntityType(),
        std::string(G4BestUnit(volume_solids.back().volume, "Volume")),
        std::string(G4BestUnit(volume_solids.back().surface, "Surface"))
    );
  }

  // calculate the total volume/surface/mass.
  volume_solids.recalc_total(fWeightByMass, fWeightByMassIsotopeZ, fWeightByMassIsotopeA);

  RMGLog::Out(
      RMGLog::detail,
      "Will sample points in the ",
      fOnSurface ? "surface" : "bulk",
      " of geometrical volumes"
  );
  if (fWeightByMass && fOnSurface) {
    RMGLog::Out(RMGLog::fatal, "cannot sample from surface while weighting by mass");
  }
}

void RMGVertexConfinement::Reset() {
  // take lock, just not to race with the fVolumesInitialized flag elsewhere.

  G4AutoLock lock(&fGeometryMutex);
  fVolumesInitialized = false;
  fPhysicalVolumes.clear();
  fGeomVolumeSolids.clear();
  fExcludedGeomVolumeSolids.clear();
  fUnionVolumes.clear();

  // de-register and free the solids we allocated ourselves (bounding boxes and geometrical
  // sampling shapes); otherwise reconfiguring leaks them and their auto-generated names collide.
  for (auto* solid : fOwnedSolids) {
    G4SolidStore::DeRegister(solid);
    delete solid;
  }
  fOwnedSolids.clear();

  fPhysicalVolumeNameRegexes.clear();
  fPhysicalVolumeCopyNrRegexes.clear();
  fGeomVolumeData.clear();
  fExcludedGeomVolumeData.clear();

  fSamplingMode = SamplingMode::kUnionAll;
  fFirstSamplingVolumeType = VolumeType::kUnset;

  fOnSurface = false;
  fForceContainmentCheck = false;
  fDepthProfile = {};
}

bool RMGVertexConfinement::GenerateVertex(G4ThreeVector& vertex) {
  auto time_sampling_start = std::chrono::high_resolution_clock::now();

  bool res = ActualGenerateVertex(vertex);

  auto time_sampling_end = std::chrono::high_resolution_clock::now();
  fVertexGenerationTime += std::chrono::duration_cast<std::chrono::nanoseconds>(
      time_sampling_end - time_sampling_start
  );

  return res;
}

bool RMGVertexConfinement::ActualGenerateVertex(G4ThreeVector& vertex) {
  // configure sampling volumes (does not do anything if this is not the first
  // call)
  if (!fVolumesInitialized) {
    G4AutoLock lock(&fGeometryMutex);
    if (!fVolumesInitialized) {
      fDepthProfile.Validate();
      this->InitializePhysicalVolumes();
      this->InitializeGeometricalVolumes(true);
      this->InitializeGeometricalVolumes(false);

      // cache the merged collection used by kUnionAll, so it is not rebuilt every event.
      fUnionVolumes.clear();
      fUnionVolumes.insert(fGeomVolumeSolids);
      fUnionVolumes.insert(fPhysicalVolumes);

      fVolumesInitialized = true;
    }
  }

  RMGLog::OutDev(
      RMGLog::debug_event,
      "Sampling mode: ",
      magic_enum::enum_name<SamplingMode>(fSamplingMode)
  );

  switch (fSamplingMode) {
    case SamplingMode::kIntersectPhysicalWithGeometrical: {
      if (fGeomVolumeSolids.empty() or fPhysicalVolumes.empty()) {
        RMGLog::Out(
            RMGLog::fatal,
            "'IntersectPhysicalWithGeometrical' mode is set but ",
            "either no physical or no geometrical volumes have been added"
        );
      }

      int calls = 0;

      while (calls <= RMGVVertexGenerator::fMaxAttempts) {
        calls++;

        // choose a volume
        const SampleableObject* choice_nonconst{};
        bool physical_first = true;

        // for surface events the user has to chose which volume type to sample first
        if (fOnSurface) {

          if (fFirstSamplingVolumeType == VolumeType::kUnset)
            RMGLog::Out(
                RMGLog::fatal,
                "For surface sampling vertex confinment mode it is required ",
                "to set the type of volume to sample first (geometrical or physical)."
            );


          physical_first = fFirstSamplingVolumeType == VolumeType::kPhysical;
          choice_nonconst = physical_first ? &fPhysicalVolumes.SurfaceWeightedRand()
                                           : &fGeomVolumeSolids.SurfaceWeightedRand();
        } else {
          // for volume sampling the user can specify the volume to sample first else the set
          // with smaller total volume is used
          physical_first = fFirstSamplingVolumeType == VolumeType::kUnset
                               ? fGeomVolumeSolids.total_volume > fPhysicalVolumes.total_volume
                               : fFirstSamplingVolumeType == VolumeType::kPhysical;

          choice_nonconst = physical_first ? &fPhysicalVolumes.VolumeWeightedRand(fWeightByMass)
                                           : &fGeomVolumeSolids.VolumeWeightedRand(fWeightByMass);
        }

        const auto& choice = *choice_nonconst;
        choice_nonconst = nullptr;

        // generate a candidate vertex
        auto& counters = fCounters[&choice];
        bool success = choice.Sample(vertex, fMaxAttempts, fForceContainmentCheck, counters);

        if (!success) {
          RMGLog::Out(RMGLog::error, "Sampling unsuccessful return dummy vertex");
          vertex = RMGVVertexGenerator::kDummyPrimaryPosition;
          return false;
        }

        // is it also in the other volume class (geometrical/physical)?
        if (physical_first ? fGeomVolumeSolids.IsInside(vertex) : fPhysicalVolumes.IsInside(vertex)) {
          counters.Accept(vertex, !fOnSurface);
          return true;
        }
      }

      if (calls >= RMGVVertexGenerator::fMaxAttempts) {
        RMGLog::Out(
            RMGLog::error,
            "Exceeded maximum number of allowed iterations (",
            RMGVVertexGenerator::fMaxAttempts,
            "), check that your volumes are efficiently ",
            "sampleable and try, eventually, to increase the threshold through the dedicated ",
            "macro command. Returning dummy vertex"
        );
      }

      // everything has failed so return the dummy vertex
      vertex = RMGVVertexGenerator::kDummyPrimaryPosition;
      return false;
    }

    case SamplingMode::kSubtractGeometrical: {
      if (fGeomVolumeSolids.empty() and fPhysicalVolumes.empty()) {
        RMGLog::Out(
            RMGLog::fatal,
            "'SubtractGeometrical' mode is set but ",
            " no physical and no geometrical volumes have been added"
        );
      }

      bool has_physical = not fPhysicalVolumes.empty();
      bool has_geometrical = not fGeomVolumeSolids.empty();

      if (fFirstSamplingVolumeType == VolumeType::kPhysical and not has_physical)
        RMGLog::Out(RMGLog::fatal, "Cannot sample first from physical volumes when none are set.");

      if (fFirstSamplingVolumeType == VolumeType::kGeometrical and not has_geometrical)
        RMGLog::Out(RMGLog::fatal, "Cannot sample first from geometrical volumes when none are set.");

      int calls = 0;

      while (calls <= RMGVVertexGenerator::fMaxAttempts) {
        calls++;

        // choose a volume
        const SampleableObject* choice_nonconst{};
        bool physical_first = true;

        if (fOnSurface) {
          // check the user has set which volume to sample first from
          if (fFirstSamplingVolumeType == VolumeType::kUnset)
            RMGLog::Out(
                RMGLog::fatal,
                "For surface sampling vertex confinment mode it is required ",
                "to set the type of volume to sample first (geometrical or physical)."
            );

          physical_first = fFirstSamplingVolumeType == VolumeType::kPhysical;


          choice_nonconst = physical_first ? &fPhysicalVolumes.SurfaceWeightedRand()
                                           : &fGeomVolumeSolids.SurfaceWeightedRand();
        } else {
          // if both physical and geometrical volumes are present and order is
          // not set choose based on the total volume
          if (fFirstSamplingVolumeType == VolumeType::kUnset && has_geometrical && has_physical)
            physical_first = fGeomVolumeSolids.total_volume > fPhysicalVolumes.total_volume;
          else if (has_physical && not has_geometrical) physical_first = true;
          else if (has_geometrical && not has_physical) physical_first = false;
          else physical_first = (fFirstSamplingVolumeType == VolumeType::kPhysical);

          choice_nonconst = physical_first ? &fPhysicalVolumes.VolumeWeightedRand(fWeightByMass)
                                           : &fGeomVolumeSolids.VolumeWeightedRand(fWeightByMass);
        }

        const auto& choice = *choice_nonconst;
        choice_nonconst = nullptr;

        // generate a candidate vertex
        auto& counters = fCounters[&choice];
        bool success = choice.Sample(vertex, fMaxAttempts, fForceContainmentCheck, counters);

        if (!success) {
          RMGLog::Out(RMGLog::error, "Sampling unsuccessful, return dummy vertex");
          vertex = RMGVVertexGenerator::kDummyPrimaryPosition;
          return false;
        }

        // check for intersections
        bool accept = false;

        if (physical_first && has_geometrical) {
          if (fGeomVolumeSolids.IsInside(vertex)) accept = true;
        } else if (not physical_first && has_physical) {
          if (fPhysicalVolumes.IsInside(vertex)) accept = true;
        } else {
          accept = true;
        }
        RMGLog::Out(
            RMGLog::debug_event,
            accept ? "Chosen vertex passes intersection criteria "
                   : "Chosen vertex fails intersection criteria. "
        );

        // now check for subtractions
        if (accept && !fExcludedGeomVolumeSolids.IsInside(vertex)) {
          counters.Accept(vertex, !fOnSurface);
          return true;
        }

        RMGLog::Out(RMGLog::debug_event, "Chosen vertex fails intersection criteria.");
      }

      if (calls >= RMGVVertexGenerator::fMaxAttempts) {
        RMGLog::Out(
            RMGLog::error,
            "Exceeded maximum number of allowed iterations (",
            RMGVVertexGenerator::fMaxAttempts,
            "), check that your volumes are efficiently ",
            "sampleable and try, eventually, to increase the threshold through the dedicated ",
            "macro command. Returning dummy vertex"
        );
      }

      // everything has failed so return the dummy vertex
      vertex = RMGVVertexGenerator::kDummyPrimaryPosition;
      return false;
    }

    case SamplingMode::kUnionAll: {
      // strategy: just sample uniformly in/on all geometrical and physical volumes.

      if (fUnionVolumes.empty()) {
        RMGLog::Out(
            RMGLog::fatal,
            "No volumes to sample vertices from. Add physical volumes with ",
            "/RMG/Generator/Confinement/Physical/AddVolume or solids with ",
            "/RMG/Generator/Confinement/Geometrical/AddSolid"
        );
      }

      // chose a volume to sample from
      const auto& choice = fOnSurface ? fUnionVolumes.SurfaceWeightedRand()
                                      : fUnionVolumes.VolumeWeightedRand(fWeightByMass);

      // do the sampling
      auto& counters = fCounters[&choice];
      bool success = choice.Sample(vertex, fMaxAttempts, fForceContainmentCheck, counters);

      if (!success) {
        RMGLog::Out(RMGLog::error, "Sampling unsuccessful return dummy vertex");
        vertex = RMGVVertexGenerator::kDummyPrimaryPosition;
        return false;
      }
      counters.Accept(vertex, !fOnSurface);
      return true;
    }

    default: {
      RMGLog::Out(RMGLog::error, "Sampling mode not implemented, returning dummy vertex");
      vertex = RMGVVertexGenerator::kDummyPrimaryPosition;
      return false;
    }
  }
}

void RMGVertexConfinement::SetSamplingModeString(std::string mode) {
  try {
    this->SetSamplingMode(RMGTools::ToEnum<SamplingMode>(mode, "sampling mode"));
  } catch (const std::bad_cast&) { return; }
}

void RMGVertexConfinement::SetFirstSamplingVolumeTypeString(std::string type) {
  try {
    this->SetFirstSamplingVolumeType(RMGTools::ToEnum<VolumeType>(type, "volume type"));
  } catch (const std::bad_cast&) { return; }
}

void RMGVertexConfinement::SetDepthProfileTypeString(std::string type) {
  try {
    fDepthProfile.type = RMGTools::ToEnum<DepthProfile::Type>(type, "depth profile type");
  } catch (const std::bad_cast&) { return; }
}

void RMGVertexConfinement::AddPhysicalVolumeNameRegex(std::string name, std::string copy_nr) {
  if (copy_nr.empty()) copy_nr = ".*"; // for default arg from messenger.
  if (!fPhysicalVolumes.empty()) {
    RMGLog::Out(
        RMGLog::fatal,
        "Volumes for vertex confinement have already been initialized, no change possible!"
    );
  }
  fPhysicalVolumeNameRegexes.emplace_back(name);
  fPhysicalVolumeCopyNrRegexes.emplace_back(copy_nr);
}

void RMGVertexConfinement::AddGeometricalVolumeString(std::string solid) {
  GenericGeometricalSolidData data;
  data.solid_type = RMGTools::ToEnum<GeometricalSolidType>(solid, "solid type");
  fGeomVolumeData.push_back(data);
  fLastSolidExcluded = false;
}

void RMGVertexConfinement::AddExcludedGeometricalVolumeString(std::string solid) {
  GenericGeometricalSolidData data;
  data.solid_type = RMGTools::ToEnum<GeometricalSolidType>(solid, "solid type");
  fExcludedGeomVolumeData.push_back(data);
  fLastSolidExcluded = true;

  if (fSamplingMode != SamplingMode::kSubtractGeometrical) {
    RMGLog::Out(
        RMGLog::fatal,
        "Cannot set excluded geometrical regions in any other sampling mode",
        "' than kSubtractGeometrical"
    );
  }
}

RMGVertexConfinement::GenericGeometricalSolidData& RMGVertexConfinement::SafeBack(
    std::optional<GeometricalSolidType> solid_type
) {


  // checks - need to be performed both for GeomVolume and ExcludedGeomVolume
  auto& volume_solids = fLastSolidExcluded ? fExcludedGeomVolumeSolids : fGeomVolumeSolids;
  auto& volume_data = fLastSolidExcluded ? fExcludedGeomVolumeData : fGeomVolumeData;
  auto command_name = fLastSolidExcluded ? "AddExcludedSolid" : "AddSolid";

  if (volume_data.empty()) {
    RMGLog::Out(
        RMGLog::fatal,
        "Must call /RMG/Generator/Confinement/Geometrical/",
        command_name,
        "' before setting any geometrical parameter value"
    );
  }

  if (!volume_solids.empty()) {
    RMGLog::Out(
        RMGLog::fatal,
        "Solids for vertex confinement have already been initialized, no change possible!"
    );
  }


  if (solid_type.has_value() && volume_data.back().solid_type != solid_type) {
    RMGLog::OutFormat(
        RMGLog::fatal,
        "Trying to modify non-{0} as {0}",
        magic_enum::enum_name<GeometricalSolidType>(solid_type.value())
    );
  }

  return volume_data.back();
}

void RMGVertexConfinement::BeginOfRunAction(const G4Run*) {
  // Reset all timers and counters before the next run. The master thread starts the run before
  // the worker threads.
  fCounters.clear();
  fVertexGenerationTime = std::chrono::nanoseconds::zero();

  if (G4Threading::IsMasterThread()) {
    G4AutoLock lock(&fStatsMutex);
    fMergedCounters.clear();
    fMergedVertexGenerationTime = std::chrono::nanoseconds::zero();
  }
}

void RMGVertexConfinement::EndOfRunAction(const G4Run* run) {
  // sum the counters of all threads. The master thread ends the run after the worker threads,
  // so it reports the summary.
  {
    G4AutoLock lock(&fStatsMutex);
    for (const auto& [obj, c] : fCounters) fMergedCounters[obj] += c;
    fMergedVertexGenerationTime += fVertexGenerationTime;
  }
  if (!G4Threading::IsMasterThread()) return;

  auto n_ev = run->GetNumberOfEvent();
  if (n_ev == 0) return;

  // estimate the volume (mass) of the region where vertices are accepted. For each sampled
  // volume, it is V_solid * a * <y>, where V_solid is the volume of the solid where candidates are
  // uniformly drawn, a the fraction of candidates inside the volume and <y> the average, over
  // these candidates, of y = 1 (y = density) if the vertex is accepted, 0 otherwise.
  size_t n_drawn = 0;
  double volume = 0, volume_var = 0, mass = 0, mass_var = 0;
  for (const auto& [obj, c] : fMergedCounters) {
    n_drawn += c.n_drawn;
    if (fOnSurface or c.n_inside == 0) continue;

    const double v_solid = obj->sampling_solid->GetCubicVolume();
    const double a = 1. * c.n_inside / c.n_drawn;
    // add value and binomial variance of the estimate, given the sums of y and y^2
    auto add = [&](double sum, double sum2, double& val, double& var) {
      const double y = sum / c.n_inside;
      val += v_solid * a * y;
      var += v_solid * v_solid *
             ((y * y * a * (1 - a) / c.n_drawn) +
              (a * a * std::max(0., (sum2 / c.n_inside) - (y * y)) / c.n_inside));
    };
    add(c.n_accepted, c.n_accepted, volume, volume_var);
    add(c.rho_sum, c.rho2_sum, mass, mass_var);
  }

  RMGLog::OutFormat(
      RMGLog::summary,
      "Stats: on average, {:.1f} candidate points were drawn to sample a valid vertex ({:.1f}% "
      "efficiency)",
      n_drawn * 1. / n_ev,
      n_drawn > 0 ? 100. * n_ev / n_drawn : 100.
  );
  if (!fOnSurface) {
    RMGLog::OutFormat(
        RMGLog::summary,
        "Stats: sampled region (estimated with the rejection method) has volume {:.6g} ± "
        "{:.2g} cm3 and mass {:.6g} ± {:.2g} kg",
        volume / CLHEP::cm3,
        std::sqrt(volume_var) / CLHEP::cm3,
        mass / CLHEP::kg,
        std::sqrt(mass_var) / CLHEP::kg
    );
  }
  RMGLog::OutFormat(
      RMGLog::summary,
      "Stats: average time to sample a vertex was {:.5f} us/event",
      fMergedVertexGenerationTime.count() / n_ev / 1000.0
  );
}

void RMGVertexConfinement::DefineCommands() {

  fMessengers.push_back(
      std::make_unique<G4GenericMessenger>(
          this,
          "/RMG/Generator/Confinement/",
          "Commands for controlling primary confinement. "
          "Available after /RMG/Generator/Confine Volume."
      )
  );

  fMessengers.back()
      ->DeclareMethod("Reset", &RMGVertexConfinement::Reset)
      .SetGuidance("Reset all parameters of vertex confinement, so that it can be reconfigured.")
      .SetStates(G4State_PreInit, G4State_Idle)
      .SetToBeBroadcasted(true);

  fMessengers.back()
      ->DeclareProperty("SampleOnSurface", fOnSurface)
      .SetGuidance("If true (or omitted argument), sample on the surface of solids")
      .SetGuidance(std::string("This is ") + (fOnSurface ? "enabled" : "disabled") + " by default")
      .SetParameterName("boolean", true)
      .SetDefaultValue("true")
      .SetStates(G4State_PreInit, G4State_Idle)
      .SetToBeBroadcasted(true);

  fMessengers.back()
      ->DeclareMethod("SampleWeightByMass", &RMGVertexConfinement::SetWeightByMass)
      .SetGuidance(
          "If true (or omitted argument), weigh the different volumes by mass and not by volume"
      )
      .SetParameterName("boolean", true)
      .SetDefaultValue("true")
      .SetStates(G4State_PreInit, G4State_Idle)
      .SetToBeBroadcasted(true);

  fMessengers.back()
      ->DeclareMethod("SampleWeightByMassIsotope", &RMGVertexConfinement::SetWeightByMassIsotope)
      .SetGuidance("Weigh the different volumes by mass of the given isotope")
      .SetGuidance(
          "The isotope is specified by its atomic number Z (number of protons) and its "
          "mass number A (number of nucleons), e.g. '32 76' for Ge-76"
      )
      .SetParameterName(0, "Z", false, false)
      .SetParameterName(1, "A", false, false)
      .SetStates(G4State_PreInit, G4State_Idle)
      .SetToBeBroadcasted(true);

  fMessengers.back()
      ->DeclareMethod("SamplingMode", &RMGVertexConfinement::SetSamplingModeString)
      .SetGuidance("Select sampling mode for volume confinement")
      .SetParameterName("mode", false)
      .SetCandidates(RMGTools::GetCandidates<SamplingMode>())
      .SetStates(G4State_PreInit, G4State_Idle)
      .SetToBeBroadcasted(true);

  fMessengers.back()
      ->DeclareMethod("FirstSamplingVolume", &RMGVertexConfinement::SetFirstSamplingVolumeTypeString)
      .SetGuidance("Select the type of volume which will be sampled first for intersections")
      .SetParameterName("type", false)
      .SetCandidates(RMGTools::GetCandidates<VolumeType>())
      .SetStates(G4State_PreInit, G4State_Idle)
      .SetToBeBroadcasted(true);


  fMessengers.back()
      ->DeclareProperty("MaxSamplingTrials", fMaxAttempts)
      .SetGuidance("Set maximum number of attempts for sampling primary positions in a volume")
      .SetParameterName("N", false)
      .SetRange("N > 0")
      .SetStates(G4State_PreInit, G4State_Idle)
      .SetToBeBroadcasted(true);


  fMessengers.back()
      ->DeclareProperty("SurfaceSampleMaxIntersections", fSurfaceSampleMaxIntersections)
      .SetGuidance(
          "Set maximum number of intersections of a line with the surface. Note: can be "
          "set to an overestimate. "
      )
      .SetParameterName("N", false)
      .SetRange("N > 1")
      .SetStates(G4State_PreInit, G4State_Idle)
      .SetToBeBroadcasted(true);

  fMessengers.back()
      ->DeclareProperty("ForceContainmentCheck", fForceContainmentCheck)
      .SetGuidance(
          "If true (or omitted argument), perform a containment check even after sampling "
          "from a natively sampleable object. This is only an extra sanity check that does"
          " not alter the behaviour."
      )
      .SetGuidance(
          std::string("This is ") + (fForceContainmentCheck ? "enabled" : "disabled") + " by default"
      )
      .SetParameterName("boolean", true)
      .SetDefaultValue("true")
      .SetStates(G4State_PreInit, G4State_Idle)
      .SetToBeBroadcasted(true);

  fMessengers.push_back(
      std::make_unique<G4GenericMessenger>(
          this,
          "/RMG/Generator/Confinement/Physical/",
          "Commands for setting physical volumes up for primary confinement"
      )
  );

  fMessengers.back()
      ->DeclareMethod("AddVolume", &RMGVertexConfinement::AddPhysicalVolumeNameRegex)
      .SetGuidance("Add physical volume(s) to sample primaries from.")
      .SetParameterName(0, "regex", false, false)
      .SetParameterName(1, "copy_nr_regex", true, false)
      .SetStates(G4State_PreInit, G4State_Idle)
      .SetToBeBroadcasted(true);

  fMessengers.push_back(
      std::make_unique<G4GenericMessenger>(
          this,
          "/RMG/Generator/Confinement/Geometrical/",
          "Commands for setting geometrical volumes up for primary confinement"
      )
  );

  fMessengers.back()
      ->DeclareMethod("AddSolid", &RMGVertexConfinement::AddGeometricalVolumeString)
      .SetGuidance("Add geometrical solid to sample primaries from")
      .SetParameterName("solid", false)
      .SetCandidates(RMGTools::GetCandidates<GeometricalSolidType>())
      .SetStates(G4State_PreInit, G4State_Idle)
      .SetToBeBroadcasted(true);

  fMessengers.back()
      ->DeclareMethod("AddExcludedSolid", &RMGVertexConfinement::AddExcludedGeometricalVolumeString)
      .SetGuidance("Add geometrical solid to exclude samples from")
      .SetParameterName("solid", false)
      .SetCandidates(RMGTools::GetCandidates<GeometricalSolidType>())
      .SetStates(G4State_PreInit, G4State_Idle)
      .SetToBeBroadcasted(true);


  // FIXME: see comment in .hh
  fMessengers.back()
      ->DeclareMethodWithUnit("CenterPositionX", "cm", &RMGVertexConfinement::SetGeomVolumeCenterX)
      .SetGuidance("Set center position (X coordinate)")
      .SetParameterName("value", false)
      .SetStates(G4State_PreInit, G4State_Idle);

  fMessengers.back()
      ->DeclareMethodWithUnit("CenterPositionY", "cm", &RMGVertexConfinement::SetGeomVolumeCenterY)
      .SetGuidance("Set center position (Y coordinate)")
      .SetParameterName("value", false)
      .SetStates(G4State_PreInit, G4State_Idle);

  fMessengers.back()
      ->DeclareMethodWithUnit("CenterPositionZ", "cm", &RMGVertexConfinement::SetGeomVolumeCenterZ)
      .SetGuidance("Set center position (Z coordinate)")
      .SetParameterName("value", false)
      .SetStates(G4State_PreInit, G4State_Idle);

  fMessengers.push_back(
      std::make_unique<G4GenericMessenger>(
          this,
          "/RMG/Generator/Confinement/Geometrical/Sphere/",
          "Commands for setting geometrical dimensions of a sampling sphere"
      )
  );

  fMessengers.back()
      ->DeclareMethodWithUnit("InnerRadius", "cm", &RMGVertexConfinement::SetGeomSphereInnerRadius)
      .SetGuidance("Set inner radius")
      .SetParameterName("L", false)
      .SetRange("L >= 0")
      .SetStates(G4State_PreInit, G4State_Idle);

  fMessengers.back()
      ->DeclareMethodWithUnit("OuterRadius", "cm", &RMGVertexConfinement::SetGeomSphereOuterRadius)
      .SetGuidance("Set outer radius")
      .SetParameterName("L", false)
      .SetRange("L > 0")
      .SetStates(G4State_PreInit, G4State_Idle);

  fMessengers.push_back(
      std::make_unique<G4GenericMessenger>(
          this,
          "/RMG/Generator/Confinement/Geometrical/Cylinder/",
          "Commands for setting geometrical dimensions of a sampling cylinder"
      )
  );

  fMessengers.back()
      ->DeclareMethodWithUnit("InnerRadius", "cm", &RMGVertexConfinement::SetGeomCylinderInnerRadius)
      .SetGuidance("Set inner radius")
      .SetParameterName("L", false)
      .SetRange("L >= 0")
      .SetStates(G4State_PreInit, G4State_Idle);

  fMessengers.back()
      ->DeclareMethodWithUnit("OuterRadius", "cm", &RMGVertexConfinement::SetGeomCylinderOuterRadius)
      .SetGuidance("Set outer radius")
      .SetParameterName("L", false)
      .SetRange("L > 0")
      .SetStates(G4State_PreInit, G4State_Idle);

  fMessengers.back()
      ->DeclareMethodWithUnit("Height", "cm", &RMGVertexConfinement::SetGeomCylinderHeight)
      .SetGuidance("Set height")
      .SetParameterName("L", false)
      .SetRange("L > 0")
      .SetStates(G4State_PreInit, G4State_Idle);

  fMessengers.back()
      ->DeclareMethodWithUnit("StartingAngle", "deg", &RMGVertexConfinement::SetGeomCylinderStartingAngle)
      .SetGuidance("Set starting angle")
      .SetParameterName("A", false)
      .SetStates(G4State_PreInit, G4State_Idle);

  fMessengers.back()
      ->DeclareMethodWithUnit("SpanningAngle", "deg", &RMGVertexConfinement::SetGeomCylinderSpanningAngle)
      .SetGuidance("Set spanning angle")
      .SetParameterName("A", false)
      .SetStates(G4State_PreInit, G4State_Idle);

  fMessengers.push_back(
      std::make_unique<G4GenericMessenger>(
          this,
          "/RMG/Generator/Confinement/Geometrical/Box/",
          "Commands for setting geometrical dimensions of a sampling box"
      )
  );

  fMessengers.back()
      ->DeclareMethodWithUnit("XLength", "cm", &RMGVertexConfinement::SetGeomBoxXLength)
      .SetGuidance("Set X length")
      .SetParameterName("L", false)
      .SetRange("L > 0")
      .SetStates(G4State_PreInit, G4State_Idle);

  fMessengers.back()
      ->DeclareMethodWithUnit("YLength", "cm", &RMGVertexConfinement::SetGeomBoxYLength)
      .SetGuidance("Set Y length")
      .SetParameterName("L", false)
      .SetRange("L > 0")
      .SetStates(G4State_PreInit, G4State_Idle);

  fMessengers.back()
      ->DeclareMethodWithUnit("ZLength", "cm", &RMGVertexConfinement::SetGeomBoxZLength)
      .SetGuidance("Set Z length")
      .SetParameterName("L", false)
      .SetRange("L > 0")
      .SetStates(G4State_PreInit, G4State_Idle);

  fMessengers.push_back(
      std::make_unique<G4GenericMessenger>(
          this,
          "/RMG/Generator/Confinement/DepthProfile/",
          "Commands for configuring a depth profile that displaces surface-sampled vertices "
          "inward into the material. Only active when SampleOnSurface is true."
      )
  );

  fMessengers.back()
      ->DeclareMethod("Type", &RMGVertexConfinement::SetDepthProfileTypeString)
      .SetGuidance(
          "Set the depth profile distribution type. "
          "Use 'None' to disable (default), 'Exponential', 'TruncatedGaussian', or 'Uniform'."
      )
      .SetParameterName("type", false)
      .SetCandidates(RMGTools::GetCandidates<DepthProfile::Type>())
      .SetStates(G4State_PreInit, G4State_Idle)
      .SetToBeBroadcasted(true);

  fMessengers.back()
      ->DeclareMethodWithUnit("Mean", "mm", &RMGVertexConfinement::SetDepthProfileMean)
      .SetGuidance(
          "Mean depth for Exponential (1/λ) and TruncatedGaussian distributions. "
          "Value is in Geant4 length units."
      )
      .SetParameterName("depth", false)
      .SetRange("depth >= 0")
      .SetStates(G4State_PreInit, G4State_Idle)
      .SetToBeBroadcasted(true);

  fMessengers.back()
      ->DeclareMethodWithUnit("Sigma", "mm", &RMGVertexConfinement::SetDepthProfileSigma)
      .SetGuidance(
          "Standard deviation for the TruncatedGaussian distribution. "
          "Value is in Geant4 length units."
      )
      .SetParameterName("sigma", false)
      .SetRange("sigma > 0")
      .SetStates(G4State_PreInit, G4State_Idle)
      .SetToBeBroadcasted(true);

  fMessengers.back()
      ->DeclareMethodWithUnit("RangeLow", "mm", &RMGVertexConfinement::SetDepthProfileRangeLo)
      .SetGuidance(
          "Lower bound of the depth range for Uniform and TruncatedGaussian distributions. "
          "Value is in Geant4 length units."
      )
      .SetParameterName("depth", false)
      .SetRange("depth >= 0")
      .SetStates(G4State_PreInit, G4State_Idle)
      .SetToBeBroadcasted(true);

  fMessengers.back()
      ->DeclareMethodWithUnit("RangeHigh", "mm", &RMGVertexConfinement::SetDepthProfileRangeHi)
      .SetGuidance(
          "Upper bound of the depth range for Uniform and TruncatedGaussian distributions. "
          "Value is in Geant4 length units."
      )
      .SetParameterName("depth", false)
      .SetRange("depth > 0")
      .SetStates(G4State_PreInit, G4State_Idle)
      .SetToBeBroadcasted(true);
}

// vim: tabstop=2 shiftwidth=2 expandtab
