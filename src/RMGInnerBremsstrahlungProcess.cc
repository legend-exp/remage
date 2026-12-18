// Copyright (C) 2025 Zichen "Francis" Wang <https://orcid.org/0009-0007-4386-0819>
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

#include "RMGInnerBremsstrahlungProcess.hh"

#include <algorithm>
#include <cmath>
#include <mutex>
#include <vector>

#include "G4AntiNeutrinoE.hh"
#include "G4DynamicParticle.hh"
#include "G4Electron.hh"
#include "G4Gamma.hh"
#include "G4NeutrinoE.hh"
#include "G4PhysicalConstants.hh"
#include "G4Positron.hh"
#include "G4ProductionCutsTable.hh"
#include "G4RandomDirection.hh"
#include "G4Step.hh"
#include "G4Track.hh"
#include "G4VParticleChange.hh"
#include "Randomize.hh"

#include "RMGLog.hh"

RMGInnerBremsstrahlungProcess::RMGInnerBremsstrahlungProcess(
    const G4String& aNamePrefix,
    G4ProcessType aType
)
    : G4WrapperProcess(aNamePrefix, aType) {
  this->DefineCommands();
}

G4VParticleChange* RMGInnerBremsstrahlungProcess::AtRestDoIt(const G4Track& aTrack, const G4Step& aStep) {
  auto particle_change = pRegProcess->AtRestDoIt(aTrack, aStep);

  // If IB is disabled or no secondaries produced, return unchanged
  if (!fEnabled || particle_change->GetNumberOfSecondaries() == 0) { return particle_change; }

  RMGLog::OutFormat(RMGLog::debug_event, "{}: Processing decay at rest", GetProcessName());

  // Generate Inner Bremsstrahlung for any beta electrons in the secondaries
  GenerateInnerBremsstrahlungForSecondaries(particle_change, aTrack);

  return particle_change;
}


G4VParticleChange* RMGInnerBremsstrahlungProcess::PostStepDoIt(
    const G4Track& aTrack,
    const G4Step& aStep
) {
  auto particle_change = pRegProcess->PostStepDoIt(aTrack, aStep);

  // If IB is disabled or no secondaries produced, return unchanged
  if (!fEnabled || particle_change->GetNumberOfSecondaries() == 0) { return particle_change; }

  RMGLog::OutFormat(RMGLog::debug_event, "{}: Processing decay", GetProcessName());

  // Generate Inner Bremsstrahlung for any beta electrons in the secondaries
  GenerateInnerBremsstrahlungForSecondaries(particle_change, aTrack);

  return particle_change;
}

void RMGInnerBremsstrahlungProcess::GenerateInnerBremsstrahlungForSecondaries(
    G4VParticleChange* particle_change,
    const G4Track& parent_track
) {

  std::vector<double> log_omegas, cdf;

  // photons below the gamma production cut of the material where the decay happens are not emitted
  const auto cuts = G4ProductionCutsTable::GetProductionCutsTable()->GetEnergyCutsVector(idxG4GammaCut);
  const double gamma_cut = cuts->at(parent_track.GetMaterialCutsCouple()->GetIndex());

  // Snapshot the count before appending secondaries below.
  const int num_secondaries = particle_change->GetNumberOfSecondaries();

  // Beta electrons (positrons) come with an electron antineutrino (neutrino), conversion and
  // Auger electrons do not.
  bool has_anti_nu_e = false;
  bool has_nu_e = false;
  for (int i = 0; i < num_secondaries; i++) {
    auto def = particle_change->GetSecondary(i)->GetDefinition();
    if (def == G4AntiNeutrinoE::Definition()) has_anti_nu_e = true;
    if (def == G4NeutrinoE::Definition()) has_nu_e = true;
  }

  for (int i = 0; i < num_secondaries; i++) {
    auto secondary_track = particle_change->GetSecondary(i);
    auto def = secondary_track->GetDefinition();

    bool is_beta = (def == G4Electron::Definition() && has_anti_nu_e) ||
                   (def == G4Positron::Definition() && has_nu_e);
    if (!is_beta) continue;

    auto electron_energy = secondary_track->GetKineticEnergy();
    if (electron_energy <= gamma_cut) continue;

    // The bound is cheap to compute, and the spectrum is integrated only for the few electrons
    // whose random number falls below it.
    const double rand = G4UniformRand();
    if (rand >= EmissionProbabilityBound(electron_energy, gamma_cut) * fBiasingFactor) continue;

    // Compute the IB spectrum once and reuse it for both the emission probability and the
    // photon-energy sampling.
    auto ib_probability = ComputeIBSpectrum(electron_energy, gamma_cut, log_omegas, cdf) *
                          fBiasingFactor;

    // the biasing factor is user-settable and unbounded, so the scaled probability can exceed 1.
    if (ib_probability > 1.0) {
      if (!fWarnedProbabilityClamp) {
        RMGLog::OutFormat(
            RMGLog::warning,
            "{}: the IB probability of a {:.1f} keV beta electron times the biasing factor {:.3g} "
            "is {:.3g}. It is set to 1, so the IB photon spectrum is no longer the true one "
            "multiplied by the biasing factor. Use a smaller biasing factor. This warning is shown "
            "only once per thread",
            GetProcessName(),
            electron_energy / CLHEP::keV,
            fBiasingFactor,
            ib_probability
        );
        fWarnedProbabilityClamp = true;
      }
      ib_probability = 1.0;
    }

    RMGLog::OutFormat(
        RMGLog::debug_event,
        "{}: Beta electron energy: {:.3f} keV, IB probability: {:.6f}",
        GetProcessName(),
        electron_energy / CLHEP::keV,
        ib_probability
    );

    // Sample whether IB occurs
    if (rand >= ib_probability) continue;

    // Sample photon energy from IB spectrum
    auto gamma_energy = SamplePhotonEnergy(log_omegas, cdf);

    // The IB photon carries away part of the beta's energy, so it must be taken from the electron
    // rather than created from nothing. The spectrum ends at the electron kinetic energy, guard
    // against rounding at the endpoint.
    if (gamma_energy >= electron_energy) continue;

    // Give the photon a random direction and rebalance the electron kinematics so that both energy
    // and momentum direction are conserved: the electron loses gamma_energy of kinetic energy and
    // recoils.
    auto gamma_direction = G4RandomDirection();
    auto electron_momentum = secondary_track->GetMomentum();
    auto residual_momentum = electron_momentum - gamma_energy * gamma_direction;

    secondary_track->SetKineticEnergy(electron_energy - gamma_energy);
    if (residual_momentum.mag2() > 0.0) {
      secondary_track->SetMomentumDirection(residual_momentum.unit());
    }

    // Get position and time from the decay location
    auto position = secondary_track->GetPosition();
    auto time = secondary_track->GetGlobalTime();
    auto touchable = secondary_track->GetTouchableHandle();

    // Create the IB gamma ray as an additional secondary
    auto dyn_particle = new G4DynamicParticle(G4Gamma::Definition(), gamma_direction, gamma_energy);
    auto ib_gamma_track = new G4Track(dyn_particle, time, position);
    ib_gamma_track->SetTouchableHandle(touchable);
    ib_gamma_track->SetParentID(parent_track.GetTrackID()); // Same parent as decay
    ib_gamma_track->SetTrackStatus(fAlive);

    // Add the IB gamma through as additional secondary.
    particle_change->AddSecondary(ib_gamma_track);

    RMGLog::OutFormat(
        RMGLog::debug_event,
        "{}: Generated IB photon {:.3f} keV from beta {:.3f} keV",
        GetProcessName(),
        gamma_energy / CLHEP::keV,
        electron_energy / CLHEP::keV
    );
  }
}

double RMGInnerBremsstrahlungProcess::PhiFunction(double W_prime, double omega) {
  // Ensure W is physically meaningful
  double W = W_prime - omega;
  if (W <= 1.0) // Below rest mass energy
    return 0.0;

  double p = std::sqrt((W * W) - 1.0); // Momentum of electron after photon emission
  double p_prime = std::sqrt((W_prime * W_prime) - 1.0); // Momentum before photon emission

  if (p_prime <= 0.0 || omega <= 0.0) return 0.0;

  double bracket_term = (((W * W + W_prime * W_prime) / (W_prime * p)) * std::log(W + p)) - 2.0;

  double result = (CLHEP::fine_structure_const * p) / (pi * omega * p_prime) * bracket_term;
  return std::max(0.0, result); // Ensure non-negative results
}

double RMGInnerBremsstrahlungProcess::ComputeIBSpectrum(
    double electron_energy,
    double gamma_cut,
    std::vector<double>& log_omegas,
    std::vector<double>& cdf
) {
  log_omegas.clear();
  cdf.clear();

  // photon energies in units of the electron mass, from the gamma cut to the full kinetic energy
  const double omega_min = gamma_cut / CLHEP::electron_mass_c2;
  const double omega_max = electron_energy / CLHEP::electron_mass_c2;
  if (omega_max <= omega_min) return 0.0;

  const double W_prime = omega_max + 1.0;

  // Phi behaves like 1/omega at low omega, so omega * Phi is integrated over a grid equally spaced
  // in ln(omega). cdf[i] holds the integral up to log_omegas[i], and cdf.back() the total
  // emission probability.
  const int num_points = 100;
  const double log_min = std::log(omega_min);
  const double delta = (std::log(omega_max) - log_min) / (num_points - 1);

  log_omegas.reserve(num_points);
  cdf.reserve(num_points);

  double total = 0.0;
  double prev = 0.0;
  for (int i = 0; i < num_points; i++) {
    double log_omega = log_min + (i * delta);
    double omega = std::exp(log_omega);
    double f = omega * PhiFunction(W_prime, omega);
    if (i > 0) total += 0.5 * (prev + f) * delta;
    log_omegas.push_back(log_omega);
    cdf.push_back(total);
    prev = f;
  }

  return total;
}

double RMGInnerBremsstrahlungProcess::EmissionProbabilityBound(double electron_energy, double gamma_cut) {
  const double W_prime = (electron_energy / CLHEP::electron_mass_c2) + 1.0;
  const double p_prime = std::sqrt((W_prime * W_prime) - 1.0);
  return CLHEP::fine_structure_const / CLHEP::pi *
         ((2.0 * W_prime / p_prime * std::log(W_prime + p_prime)) - 2.0) *
         std::log(electron_energy / gamma_cut);
}

double RMGInnerBremsstrahlungProcess::SamplePhotonEnergy(
    const std::vector<double>& log_omegas,
    const std::vector<double>& cdf
) {
  // find the interval of the cumulative integral that contains the random value, then interpolate
  // linearly in ln(omega) inside it
  const double target = G4UniformRand() * cdf.back();
  const auto i = std::lower_bound(cdf.begin() + 1, cdf.end(), target) - cdf.begin();
  const double frac = cdf[i] > cdf[i - 1] ? (target - cdf[i - 1]) / (cdf[i] - cdf[i - 1]) : 0.0;

  return std::exp(log_omegas[i - 1] + (frac * (log_omegas[i] - log_omegas[i - 1]))) *
         CLHEP::electron_mass_c2;
}

void RMGInnerBremsstrahlungProcess::DefineCommands() {

  // One process instance is constructed per radioactive nucleus, but the biasing factor and its
  // messenger are shared. Register the messenger only once, otherwise hundreds of
  // messengers would be created at the same command path.
  static std::once_flag messenger_flag;
  std::call_once(messenger_flag, [] {
    fMessenger = std::make_unique<G4GenericMessenger>(
        nullptr,
        "/RMG/Processes/InnerBremsstrahlung/",
        "Commands for controlling the inner bremsstrahlung process. "
        "Available after /run/initialize, if /RMG/Processes/EnableInnerBremsstrahlung is set."
    );

    fMessenger->DeclareProperty("BiasingFactor", fBiasingFactor)
        .SetGuidance("Multiply the IB emission probability by this factor")
        .SetGuidance(
            "The multiplied probability must stay below 1 for every beta electron, "
            "otherwise it is set to 1 and the photon spectrum is distorted"
        )
        .SetParameterName("factor", false)
        .SetStates(G4State_PreInit, G4State_Idle);
  });
}
