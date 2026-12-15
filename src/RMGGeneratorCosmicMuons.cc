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

#include "RMGGeneratorCosmicMuons.hh"

#include <cmath>
#include <cstdint>

#include "G4GenericMessenger.hh"
#include "G4ParticleGun.hh"
#include "G4ParticleMomentum.hh"
#include "G4ParticleTypes.hh"
#include "G4ThreeVector.hh"
#include "Randomize.hh"

#include "RMGHardware.hh"
#include "RMGLog.hh"
#include "RMGManager.hh"
#include "RMGTools.hh"

#include "EcoMug/EcoMug.h"
#include "magic_enum/magic_enum.hpp"

namespace u = CLHEP;

RMGGeneratorCosmicMuons::RMGGeneratorCosmicMuons() : RMGVGenerator("CosmicMuons") {
  this->DefineCommands();

  fEcoMug = std::make_unique<EcoMug>();
  fGun = std::make_unique<G4ParticleGun>();
}

// Need non-inline, i.e. not in header/class body, destructor to hide EcoMug from consumers
RMGGeneratorCosmicMuons::~RMGGeneratorCosmicMuons() = default; // NOLINT

void RMGGeneratorCosmicMuons::BeginOfRunAction(const G4Run*) {


  RMGLog::Out(RMGLog::debug, "Configuring EcoMug");

  switch (fSkyShape) {
    case SkyShape::kPlane: {

      const auto world_side = fSkyPlaneHeight;
      fEcoMug->SetUseSky();

      // put sky exactly on the top of the world
      fEcoMug->SetSkyCenterPosition({0, 0, world_side / u::m});

      auto sky_size = fSkyPlaneSize > 0 ? fSkyPlaneSize : world_side;
      fEcoMug->SetSkySize({sky_size / u::m, sky_size / u::m});
      break;
    }
    case SkyShape::kSphere: {
      fEcoMug->SetUseHSphere();
      fEcoMug->SetHSphereRadius(fSkyHSphereRadius / u::m);

      // place at the origin
      fEcoMug->SetHSphereCenterPosition({0., 0., 0.});

      // set angles for hemisphere
      fEcoMug->SetHSphereMinPositionTheta(fSpherePositionThetaMin / u::rad);
      fEcoMug->SetHSphereMaxPositionTheta(fSpherePositionThetaMax / u::rad);
      fEcoMug->SetHSphereMinPositionPhi(fSpherePositionPhiMin / u::rad);
      fEcoMug->SetHSphereMaxPositionPhi(fSpherePositionPhiMax / u::rad);

      break;
    }
    default: {
      RMGLog::OutFormat(
          RMGLog::fatal,
          "\"{}\" sky shape not implemented!",
          magic_enum::enum_name<SkyShape>(fSkyShape)
      );
      break;
    }
  }

  fEcoMug->SetMinimumMomentum(fMomentumMin / u::GeV);
  fEcoMug->SetMaximumMomentum(fMomentumMax / u::GeV);
  fEcoMug->SetMinimumTheta(fThetaMin / u::rad);
  fEcoMug->SetMaximumTheta(fThetaMax / u::rad);
  fEcoMug->SetMinimumPhi(fPhiMin / u::rad);
  fEcoMug->SetMaximumPhi(fPhiMax / u::rad);

  // (re-)seed EcoMug lazily on the first event of this run, see GeneratePrimaries().
  fSeeded = false;
}

void RMGGeneratorCosmicMuons::GeneratePrimaries(G4Event* event) {

  // EcoMug uses its own RNG. Seed it from the current G4 engine so that cosmic-muon runs are
  // reproducible with a user-set seed and distinct across worker threads. We must do this here
  // rather than in BeginOfRunActio, at this point the engine is at its reproducible,
  // thread-distinct state.
  if (!fSeeded) {
    auto* engine = CLHEP::HepRandom::getTheEngine();
    // draw a nonzero 64-bit seed: EcoMug sets s[0]=s[1]=seed and xoroshiro128+ degenerates to a
    // stuck all-zero state for seed==0.
    std::uint64_t seed = 0;
    while (seed == 0) {
      seed = (static_cast<std::uint64_t>(engine->operator unsigned int()) << 32) |
             static_cast<std::uint64_t>(engine->operator unsigned int());
    }
    RMGLog::OutFormat(RMGLog::debug, "Seeding EcoMug with {}", seed);
    fEcoMug->SetSeed(seed);
    fSeeded = true;
  }

  fEcoMug->Generate();

  RMGLog::OutFormat(RMGLog::debug_event, "Generated µ has charge {:+}", fEcoMug->GetCharge());
  fGun->SetNumberOfParticles(1);
  fEcoMug->GetCharge() < 0 ? fGun->SetParticleDefinition(G4MuonMinus::Definition())
                           : fGun->SetParticleDefinition(G4MuonPlus::Definition());

  const auto& pos = fEcoMug->GetGenerationPosition(); // no units, the user can decide. I use meters
  RMGLog::OutFormat(RMGLog::debug_event, "...origin ({:.4g}, {:.4g}, {:.4g}) m", pos[0], pos[1], pos[2]);
  fGun->SetParticlePosition({pos[0] * u::m, pos[1] * u::m, pos[2] * u::m});

  G4ThreeVector d_cart(1, 1, 1);
  d_cart.setTheta(fEcoMug->GetGenerationTheta()); // in rad
  d_cart.setPhi(fEcoMug->GetGenerationPhi());     // in rad
  d_cart.setMag(1);
  fGun->SetParticleMomentumDirection(d_cart);

  RMGLog::OutFormat(
      RMGLog::debug_event,
      "...direction (θ,φ) = ({:.4g}, {:.4g}) deg",
      fEcoMug->GetGenerationTheta() / u::deg,
      fEcoMug->GetGenerationPhi() / u::deg
  );
  RMGLog::OutFormat(
      RMGLog::debug_event,
      "...direction (x,y,z) = ({:.4g}, {:.4g}, {:.4g}) m",
      d_cart.getX() / u::m,
      d_cart.getY() / u::m,
      d_cart.getZ() / u::m
  );

  const auto p_tot = fEcoMug->GetGenerationMomentum() * u::GeV;
  RMGLog::OutFormat(RMGLog::debug_event, "...momentum {:.4g} GeV/c", p_tot / u::GeV);
  const auto mu_mass = G4MuonPlus::Definition()->GetPDGMass();
  fGun->SetParticleEnergy(std::sqrt((p_tot * p_tot) + (mu_mass * mu_mass)) - mu_mass);

  fGun->GeneratePrimaryVertex(event);
}

void RMGGeneratorCosmicMuons::SetSkyShape(std::string shape) {
  try {
    fSkyShape = RMGTools::ToEnum<RMGGeneratorCosmicMuons::SkyShape>(shape, "sky shape");
  } catch (const std::bad_cast&) { return; }
}

void RMGGeneratorCosmicMuons::DefineCommands() {

  // NOTE: SetUnit(Category) is not thread-safe

  fMessenger = std::make_unique<G4GenericMessenger>(
      this,
      "/RMG/Generator/CosmicMuons/",
      "Commands for controlling the µ generator. "
      "Available after /RMG/Generator/Select CosmicMuons."
  );

  fMessenger->DeclareMethod("SkyShape", &RMGGeneratorCosmicMuons::SetSkyShape)
      .SetGuidance("Geometrical shape of the µ generation surface")
      .SetParameterName("shape", false)
      .SetCandidates(RMGTools::GetCandidates<RMGGeneratorCosmicMuons::SkyShape>())
      .SetToBeBroadcasted(true)
      .SetStates(G4State_PreInit, G4State_Idle);

  fMessenger->DeclarePropertyWithUnit("SkyPlaneSize", "m", fSkyPlaneSize)
      .SetGuidance("Length of the side of the sky, if it has a planar shape")
      .SetParameterName("l", false)
      .SetRange("l > 0")
      .SetToBeBroadcasted(true)
      .SetStates(G4State_PreInit, G4State_Idle);

  fMessenger->DeclarePropertyWithUnit("SkyPlaneHeight", "m", fSkyPlaneHeight)
      .SetGuidance("Height of the sky, if it has a planar shape")
      .SetParameterName("l", false)
      .SetRange("l > 0")
      .SetToBeBroadcasted(true)
      .SetStates(G4State_PreInit, G4State_Idle);

  fMessenger->DeclarePropertyWithUnit("MomentumMin", "GeV/c", fMomentumMin)
      .SetGuidance("Minimum momentum of the generated muon")
      .SetParameterName("p", false)
      .SetRange("p >= 0 && p < 1000")
      .SetToBeBroadcasted(true)
      .SetStates(G4State_PreInit, G4State_Idle);

  fMessenger->DeclarePropertyWithUnit("MomentumMax", "GeV/c", fMomentumMax)
      .SetGuidance("Maximum momentum of the generated muon")
      .SetParameterName("p", false)
      .SetRange("p > 0 && p <= 1000")
      .SetToBeBroadcasted(true)
      .SetStates(G4State_PreInit, G4State_Idle);

  fMessenger->DeclarePropertyWithUnit("SkyHSphereRadius", "m", fSkyHSphereRadius)
      .SetGuidance("Radius of the hemi-sphere, if it has a spherical shape.")
      .SetParameterName("l", false)
      .SetRange("l > 0")
      .SetToBeBroadcasted(true)
      .SetStates(G4State_PreInit, G4State_Idle);

  fMessenger->DeclarePropertyWithUnit("ThetaMin", "deg", fThetaMin)
      .SetGuidance("Minimum azimutal angle of the generated muon momentum")
      .SetParameterName("a", false)
      .SetRange("a >= 0 && a < 90")
      .SetToBeBroadcasted(true)
      .SetStates(G4State_PreInit, G4State_Idle);

  fMessenger->DeclarePropertyWithUnit("ThetaMax", "deg", fThetaMax)
      .SetGuidance("Maximum azimutal angle of the generated muon momentum")
      .SetParameterName("a", false)
      .SetRange("a > 0 && a <= 90")
      .SetToBeBroadcasted(true)
      .SetStates(G4State_PreInit, G4State_Idle);

  fMessenger->DeclarePropertyWithUnit("PhiMin", "deg", fPhiMin)
      .SetGuidance("Minimum zenith angle of the generated muon momentum")
      .SetParameterName("a", false)
      .SetRange("a >= 0 && a < 360")
      .SetToBeBroadcasted(true)
      .SetStates(G4State_PreInit, G4State_Idle);

  fMessenger->DeclarePropertyWithUnit("PhiMax", "deg", fPhiMax)
      .SetGuidance("Maximum zenith angle of the generated muon momentum")
      .SetParameterName("a", false)
      .SetRange("a > 0 && a <= 360")
      .SetToBeBroadcasted(true)
      .SetStates(G4State_PreInit, G4State_Idle);

  fMessenger->DeclarePropertyWithUnit("SpherePositionThetaMin", "deg", fSpherePositionThetaMin)
      .SetGuidance("Minimum azimutal angle of the generated muon position on the sphere")
      .SetParameterName("a", false)
      .SetRange("a >= 0 && a < 90")
      .SetToBeBroadcasted(true)
      .SetStates(G4State_PreInit, G4State_Idle);

  fMessenger->DeclarePropertyWithUnit("SpherePositionThetaMax", "deg", fSpherePositionThetaMax)
      .SetGuidance("Maximum azimutal angle of the generated muon position on the sphere")
      .SetParameterName("a", false)
      .SetRange("a > 0 && a <= 90")
      .SetToBeBroadcasted(true)
      .SetStates(G4State_PreInit, G4State_Idle);

  fMessenger->DeclarePropertyWithUnit("SpherePositionPhiMin", "deg", fSpherePositionPhiMin)
      .SetGuidance("Minimum zenith angle of the generated muon position on the sphere")
      .SetParameterName("a", false)
      .SetRange("a >= 0 && a < 360")
      .SetToBeBroadcasted(true)
      .SetStates(G4State_PreInit, G4State_Idle);

  fMessenger->DeclarePropertyWithUnit("SpherePositionPhiMax", "deg", fSpherePositionPhiMax)
      .SetGuidance("Maximum zenith angle of the generated muon position on the sphere")
      .SetParameterName("a", false)
      .SetRange("a > 0 && a <= 360")
      .SetToBeBroadcasted(true)
      .SetStates(G4State_PreInit, G4State_Idle);
}

// vim: tabstop=2 shiftwidth=2 expandtab
