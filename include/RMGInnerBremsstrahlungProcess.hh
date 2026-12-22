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

#ifndef _RMG_INNER_BREMSSTRAHLUNG_PROCESS_HH
#define _RMG_INNER_BREMSSTRAHLUNG_PROCESS_HH

#include <memory>
#include <vector>

#include "G4GenericMessenger.hh"
#include "G4ParticleDefinition.hh"
#include "G4Positron.hh"
#include "G4Step.hh"
#include "G4Track.hh"
#include "G4VParticleChange.hh"
#include "G4WrapperProcess.hh"
#include "globals.hh"

class G4BetaDecayCorrections;

class RMGInnerBremsstrahlungProcess : public G4WrapperProcess {

  public:

    /**
     * @brief Constructs a new RMG Inner Bremsstrahlung wrapper process.
     * @details The wrapper takes the name and type of the process registered with
     * @c RegisterProcess.
     */
    RMGInnerBremsstrahlungProcess();

    /**
     * @brief Virtual destructor.
     */
    virtual ~RMGInnerBremsstrahlungProcess() = default;

    /**
     * @brief Applies Inner Bremsstrahlung generation after radioactive decay.
     *
     * This method overrides @c PostStepDoIt() of @ref G4WrapperProcess. It first calls the
     * wrapped decay process's @c PostStepDoIt() to obtain the decay products. Then it examines
     * all secondary particles, identifies beta electrons, calculates the Inner Bremsstrahlung
     * probability based on the electron energy, and generates IB photons accordingly. The IB
     * photons are created with proper kinematic properties and added to the secondary stack.
     *
     * @param aTrack The current track undergoing decay.
     * @param aStep The current step.
     * @return Pointer to the particle change with added IB photons.
     */
    G4VParticleChange* AtRestDoIt(const G4Track& aTrack, const G4Step& aStep) override;

    /**
     * @brief Applies Inner Bremsstrahlung generation after radioactive decay during step.
     *
     * This method overrides @c PostStepDoIt() of @ref G4WrapperProcess. It first calls the
     * wrapped decay process's @c PostStepDoIt() to obtain the decay products. Then it examines
     * all secondary particles, identifies beta electrons, calculates the Inner Bremsstrahlung
     * probability based on the electron energy, and generates IB photons accordingly. The IB
     * photons are created with proper kinematic properties and added to the secondary stack.
     *
     * @param aTrack The current track undergoing decay.
     * @param aStep The current step.
     * @return Pointer to the particle change with added IB photons.
     */
    G4VParticleChange* PostStepDoIt(const G4Track& aTrack, const G4Step& aStep) override;

    /**
     * @brief Enables or disables Inner Bremsstrahlung generation.
     *
     * @param enabled True to enable IB generation, false to disable.
     */
    void SetEnabled(bool enabled) { fEnabled = enabled; }

    /**
     * @brief Checks if Inner Bremsstrahlung generation is enabled.
     *
     * @return True if enabled, false otherwise.
     */
    [[nodiscard]] bool IsEnabled() const { return fEnabled; }

    /**
     * @brief Sets a scaling factor for IB probability (for systematic studies).
     * @details The factor is shared across all per-isotope process instances.
     *
     * @param factor Probability scaling factor (default 1.0).
     */
    void SetBiasingFactor(double factor) { fBiasingFactor = factor; }

    /**
     * @brief Gets the current IB probability scaling factor.
     *
     * @return Probability scaling factor.
     */
    [[nodiscard]] double GetBiasingFactor() const { return fBiasingFactor; }

    /**
     * @brief Computes the Inner Bremsstrahlung spectrum for a given electron energy.
     * @details Fills @p log_omegas (grid of ln(omega), with omega the photon energy in units of
     * the electron mass) and @p cdf (cumulative integral of the spectrum up to each grid point).
     * The same arrays are reused for photon-energy sampling, so the spectrum is integrated only
     * once per emission.
     *
     * @param electron_energy Kinetic energy of the beta electron.
     * @param gamma_cut Lowest photon energy (gamma production cut in energy units).
     * @param log_omegas Output: grid of ln(omega).
     * @param cdf Output: cumulative (unnormalized) distribution over @p log_omegas.
     * @param daughter_z Atomic number of the daughter nucleus, negative for beta+ decays.
     * @param daughter_a Mass number of the daughter nucleus.
     * @return Total IB probability (integral of the spectrum).
     */
    static double ComputeIBSpectrum(
        double electron_energy,
        double gamma_cut,
        std::vector<double>& log_omegas,
        std::vector<double>& cdf,
        int daughter_z,
        int daughter_a
    );

    /**
     * @brief Upper bound of the emission probability computed by @c ComputeIBSpectrum.
     * @details omega * Phi has no maximum inside the photon energy range, so its largest value at
     * the two ends of the range times ln(omega_max / omega_min) bounds its integral.
     *
     * @param electron_energy Kinetic energy of the beta electron, above @p gamma_cut.
     * @param gamma_cut Lowest photon energy (gamma production cut in energy units).
     * @param daughter_z Atomic number of the daughter nucleus, negative for beta+ decays.
     * @param daughter_a Mass number of the daughter nucleus.
     */
    static double EmissionProbabilityBound(
        double electron_energy,
        double gamma_cut,
        int daughter_z,
        int daughter_a
    );

    /**
     * @brief IB photon spectrum of one beta electron.
     * @details Probability that a beta electron of total energy @p W_prime emits a photon of
     * energy @p omega, per unit @p omega (both in units of the electron mass). Formula of Knipp,
     * Uhlenbeck and Bloch (KUB, Hayen et al., Rev. Mod. Phys. 90, 015008 (2018), Sec. V), times
     * the correction for the electric field of the daughter nucleus of Ivanov et al., Phys. Rev.
     * C 90, 064608 (2014), Eqs. 15 and 16: F(W) / F(W') (1 + delta2). F is the Fermi function of
     * the Geant4 beta spectrum (@c G4BetaDecayCorrections), taken at the electron total energy
     * after (W) and before (W') the emission, and delta2 is the term of order (alpha Z)^2. The
     * nuclear recoil terms are left out.
     *
     * @param W_prime Total electron energy before the emission, in units of the electron mass.
     * @param omega Photon energy, in units of the electron mass.
     * @param daughter_z Atomic number of the daughter nucleus, negative for beta+ decays.
     * @param daughter_a Mass number of the daughter nucleus.
     */
    static double PhiFunction(double W_prime, double omega, int daughter_z, int daughter_a);

  private:

    /**
     * @brief As the public @c PhiFunction, with the Fermi function @p fermi of the daughter nucleus
     * and its value @p fermi_prime at @p W_prime, which do not change along the spectrum.
     */
    static double PhiFunction(
        double W_prime,
        double omega,
        int daughter_z,
        G4BetaDecayCorrections& fermi,
        double fermi_prime
    );

    /**
     * @brief Samples a photon energy from a precomputed Inner Bremsstrahlung spectrum.
     *
     * @param log_omegas Grid of ln(omega), as filled by @c ComputeIBSpectrum.
     * @param cdf Cumulative distribution over @p log_omegas.
     * @return Sampled IB photon energy.
     */
    double SamplePhotonEnergy(const std::vector<double>& log_omegas, const std::vector<double>& cdf);

    /**
     * @brief Generates IB photons for beta electrons in the decay secondaries.
     *
     * @param particle_change Particle change object containing decay secondaries.
     * @param parent_track The original decaying nucleus track.
     */
    void GenerateInnerBremsstrahlungForSecondaries(
        G4VParticleChange* particle_change,
        const G4Track& parent_track
    );

    // messenger stuff. Static so that only one messenger is registered at the shared command path,
    // regardless of how many per-isotope process instances are constructed.
    inline static std::unique_ptr<G4GenericMessenger> fMessenger = nullptr;
    void DefineCommands();

    inline static bool fEnabled = true;
    inline static double fBiasingFactor = 1.0;
    bool fWarnedProbabilityClamp = false;
};

#endif
