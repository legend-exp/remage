// Copyright (C) 2024 Manuel Huber <https://orcid.org/0009-0000-5212-2999>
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


#include "RMGOpWLSProcess.hh"

#include <cmath>

#include "G4AffineTransform.hh"
#include "G4Box.hh"
#include "G4Material.hh"
#include "G4OpWLS.hh"
#include "G4OpWLS2.hh"
#include "G4PhysicalConstants.hh"
#include "G4SystemOfUnits.hh"
#include "G4Threading.hh"
#include "G4Tubs.hh"
#include "G4VSolid.hh"
#include "G4VTouchable.hh"
#include "Randomize.hh"

#include "RMGLog.hh"

#include "magic_enum/magic_enum.hpp"

namespace {
  constexpr auto kFastFibAttenuation = "RMG_FASTFIB_ATTENUATION";
  constexpr auto kFastFibConeAngle = "RMG_FASTFIB_CONEANGLE";
  constexpr auto kFastFibVelocity = "RMG_FASTFIB_VELOCITY";
  // distance from the fiber end face at which surviving photons are placed.
  constexpr double kEndFaceOffset = 1 * nm;
} // namespace

RMGOpWLSProcess::RMGOpWLSProcess(
    const G4String& aNamePrefix,
    G4ProcessType aType,
    bool aLimitToOnePhoton,
    bool aUseFastFiber
)
    : G4WrapperProcess(aNamePrefix, aType), fLimitToOnePhoton(aLimitToOnePhoton),
      fUseFastFiber(aUseFastFiber) {}

G4VParticleChange* RMGOpWLSProcess::PostStepDoIt(const G4Track& aTrack, const G4Step& aStep) {

  auto particleChange = pRegProcess->PostStepDoIt(aTrack, aStep);

  if (particleChange->GetNumberOfSecondaries() == 0 &&
      particleChange->GetTrackStatus() == fStopAndKill) {
    // having 0 emitted photons is still expected in some minor cases (probably when emission and
    // absorption spectra overlap).
    return particleChange;
  }

  auto mat = aTrack.GetMaterial();
  auto mpt = mat->GetMaterialPropertiesTable();

  if (fLimitToOnePhoton) {
    // ... otherwise we expect to get exactly 1 shifted photon out, and the old track to be stopped.
    if (particleChange->GetNumberOfSecondaries() != 1 ||
        particleChange->GetTrackStatus() != fStopAndKill) {
      RMGLog::OutFormat(
          RMGLog::error,
          "{}: Got unexpected particleChange with status={} numOfSecondaries={} (in material {})",
          GetProcessName(),
          magic_enum::enum_name<G4TrackStatus>(particleChange->GetTrackStatus()),
          particleChange->GetNumberOfSecondaries(),
          mat->GetName()
      );
      return particleChange;
    }

    // this case can happen when no original WLSMEANNUMBERPHOTONS had been specified. We still
    // expect to get 1 photon as asserted above, but do not have to sample the efficiency.
    if (mpt && mpt->ConstPropertyExists("RMG_WLSMEANNUMBERPHOTONS")) {
      // actually sample the WLS efficiency, and remove the (single) secondary photon if necessary.
      double mean_num = mpt->GetConstProperty("RMG_WLSMEANNUMBERPHOTONS");
      if (G4UniformRand() > mean_num) {
        particleChange->ProposeTrackStatus(fKillTrackAndSecondaries);
        return particleChange;
      }
    }
  }

  if (fUseFastFiber && mpt && mpt->GetProperty(kFastFibAttenuation)) {
    int n_survived = 0;
    for (int i = 0; i < particleChange->GetNumberOfSecondaries(); i++) {
      auto secondary = particleChange->GetSecondary(i);
      if (ApplyFastFiber(secondary, aStep)) {
        n_survived++;
      } else {
        // the secondary will still be stacked, but is not tracked any further.
        secondary->SetTrackStatus(fStopAndKill);
      }
    }
    // if no photon survived (always the case for a single lost photon), discard all secondaries
    // before stacking.
    if (n_survived == 0) particleChange->ProposeTrackStatus(fKillTrackAndSecondaries);
  }

  return particleChange;
}

bool RMGOpWLSProcess::ApplyFastFiber(G4Track* aSecondary, const G4Step& aStep) {

  const auto touchable = aStep.GetPreStepPoint()->GetTouchable();
  const auto solid = touchable->GetSolid();
  const auto mat = aStep.GetPreStepPoint()->GetMaterial();
  const auto mpt = mat->GetMaterialPropertiesTable();

  double half_z = 0;
  if (auto box = dynamic_cast<const G4Box*>(solid)) half_z = box->GetZHalfLength();
  else if (auto tubs = dynamic_cast<const G4Tubs*>(solid)) half_z = tubs->GetZHalfLength();
  else {
    RMGLog::OutFormat(
        RMGLog::fatal,
        "{}: fast fiber transport (material {}) only supports G4Box/G4Tubs solids, got {} ({}) in "
        "volume {}",
        GetProcessName(),
        mat->GetName(),
        solid->GetEntityType(),
        solid->GetName(),
        touchable->GetVolume()->GetName()
    );
    return false;
  }

  // transform into the local frame of the fiber; the fiber axis is local z.
  const auto& to_local = touchable->GetHistory()->GetTopTransform();
  const auto pos_local = to_local.TransformPoint(aSecondary->GetPosition());
  const auto dir_local = to_local.TransformAxis(aSecondary->GetMomentumDirection());

  // the emission is isotropic, so the hemisphere determines the end the photon travels towards.
  double sign = dir_local.z() > 0 ? 1. : -1.;
  if (dir_local.z() == 0) sign = G4UniformRand() < 0.5 ? 1. : -1.;
  const double dist = std::max(0., half_z - (sign * pos_local.z()));

  const auto att = mpt->GetProperty(kFastFibAttenuation);
  if ((dist > att->GetMaxEnergy() || dist < att->GetMinEnergy()) && !fWarnedOutOfRange.contains(mat)) {
    fWarnedOutOfRange.insert(mat);
    RMGLog::OutFormat(
        RMGLog::warning,
        "{}: distance {} mm outside of the range [{}, {}] mm of {} for material {}, clamping "
        "(warning only printed once)",
        GetProcessName(),
        dist / mm,
        att->GetMinEnergy() / mm,
        att->GetMaxEnergy() / mm,
        kFastFibAttenuation,
        mat->GetName()
    );
  }
  // G4PhysicsVector::Value clamps to the edge values outside of the range.
  if (G4UniformRand() >= att->Value(dist)) return false;

  // sample the direction at the end face, within the (optional) cone around the axis.
  double cone = 0;
  if (mpt->ConstPropertyExists(kFastFibConeAngle)) cone = mpt->GetConstProperty(kFastFibConeAngle);
  const double cos_theta = 1. - G4UniformRand() * (1. - std::cos(cone));
  const double sin_theta = std::sqrt(std::max(0., 1. - (cos_theta * cos_theta)));
  const double phi = CLHEP::twopi * G4UniformRand();
  const G4ThreeVector new_dir_local(
      sin_theta * std::cos(phi),
      sin_theta * std::sin(phi),
      sign * cos_theta
  );
  const G4ThreeVector new_pos_local(pos_local.x(), pos_local.y(), sign * (half_z - kEndFaceOffset));

  const auto to_global = to_local.Inverse();
  const auto new_dir = to_global.TransformAxis(new_dir_local).unit();

  // group velocity along the fiber axis.
  double velocity = 0;
  if (mpt->ConstPropertyExists(kFastFibVelocity)) {
    velocity = mpt->GetConstProperty(kFastFibVelocity);
  } else {
    double rindex = 1.;
    if (auto rindex_vec = mpt->GetProperty(kRINDEX))
      rindex = rindex_vec->Value(aSecondary->GetKineticEnergy());
    velocity = c_light / rindex;
  }

  aSecondary->SetPosition(to_global.TransformPoint(new_pos_local));
  aSecondary->SetMomentumDirection(new_dir);
  // random linear polarization perpendicular to the new direction.
  aSecondary->SetPolarization(
      new_dir.orthogonal().unit().rotate(new_dir, CLHEP::twopi * G4UniformRand())
  );
  aSecondary->SetGlobalTime(aSecondary->GetGlobalTime() + (dist / velocity));

  return true;
}

////////////////////////////////////////////////////////////////////////////////////////////

void RMGOpWLSProcess::BuildPhysicsTable(const G4ParticleDefinition& aParticleType) {

  if (!dynamic_cast<G4OpWLS*>(pRegProcess) && !dynamic_cast<G4OpWLS2*>(pRegProcess)) {
    RMGLog::OutDev(RMGLog::fatal, "RMGOpWLSProcess can only be used with OpWLS/OpWLS2");
  }

  pRegProcess->BuildPhysicsTable(aParticleType);

  const auto materialTable = G4Material::GetMaterialTable();

  if (fUseFastFiber) {
    for (auto mat : *materialTable) {
      auto mpt = mat->GetMaterialPropertiesTable();
      if (!mpt) continue;
      auto att = mpt->GetProperty(kFastFibAttenuation);
      if (!att) continue;

      bool valid = att->GetVectorLength() > 0 && att->GetMinEnergy() >= 0;
      for (size_t i = 0; i < att->GetVectorLength(); i++) {
        if ((*att)[i] < 0 || (*att)[i] > 1) valid = false;
      }
      if (!valid) {
        RMGLog::OutFormat(
            RMGLog::fatal,
            "{}: invalid {} for material {} (need non-empty, distances >= 0, values in [0,1])",
            GetProcessName(),
            kFastFibAttenuation,
            mat->GetName()
        );
      }
      RMGLog::OutFormat(
          RMGLog::detail,
          "{}: using fast fiber transport for material {} (distance range [{}, {}] mm)",
          GetProcessName(),
          mat->GetName(),
          att->GetMinEnergy() / mm,
          att->GetMaxEnergy() / mm
      );
    }
  }

  if (!fLimitToOnePhoton) return;

  RMGLog::OutFormat(RMGLog::detail, "{}: replace WLS mean number of emitted photons", GetProcessName());

  for (auto mat : *materialTable) {
    auto mpt = mat->GetMaterialPropertiesTable();
    if (!mpt || !mpt->ConstPropertyExists(kWLSMEANNUMBERPHOTONS)) continue;

    // replace the original WLS mean number property with a RMG_-prefixed one. There is no other way
    // to stop G4OpWLS from performing poissonian sampling.
    double mean_num = mpt->GetConstProperty(kWLSMEANNUMBERPHOTONS);
    if (mean_num > 1.0) {
      RMGLog::OutFormat(
          RMGLog::warning,
          "{}: found WLS mean emission number > 1 for material {} - process not applicable!",
          GetProcessName(),
          mat->GetName()
      );
      continue;
    }

    // just for safety.
    if (!G4Threading::IsMasterThread()) {
      RMGLog::OutFormat(
          RMGLog::fatal,
          "{}: trying to modify gemometry from worker thread",
          GetProcessName()
      );
      continue;
    }

    mpt->AddConstProperty("RMG_WLSMEANNUMBERPHOTONS", mean_num, true);
    mpt->RemoveConstProperty("WLSMEANNUMBERPHOTONS");

    RMGLog::OutFormat(
        RMGLog::debug,
        "{}: removed original WLS mean emission number for material {}",
        GetProcessName(),
        mat->GetName()
    );
  }
}
