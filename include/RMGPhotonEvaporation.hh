// Copyright (C) 2026 Manuel Huber <https://orcid.org/0009-0000-5212-2999>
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

#ifndef _RMG_PHOTON_EVAPORATION_HH_
#define _RMG_PHOTON_EVAPORATION_HH_

#include "G4PhotonEvaporation.hh"

/**
 * @brief Variant of @c G4PhotonEvaporation that restores internal conversion (IC) for fragments
 * without shell electrons.
 *
 * @details Since Geant4 11.4, @c G4GammaTransition only emits IC electrons if the de-exciting
 * fragment has shell electrons. Only the radioactive-decay path sets their number; the neutron
 * radiative-capture model @c G4NeutronRadCaptureHP (used by the HP physics lists) and the
 * evaporation chain after inelastic reactions create fragments with zero electrons, which
 * silently disables IC for all of their gamma cascades. This class assigns @c Z electrons (a
 * neutral atom) to such fragments before sampling the cascade, which corresponds to the behaviour
 * of Geant4 <= 11.3.
 */
class RMGPhotonEvaporation : public G4PhotonEvaporation {

  public:

    RMGPhotonEvaporation() = default;
    ~RMGPhotonEvaporation() override = default;

    RMGPhotonEvaporation(RMGPhotonEvaporation const&) = delete;
    RMGPhotonEvaporation& operator=(RMGPhotonEvaporation const&) = delete;
    RMGPhotonEvaporation(RMGPhotonEvaporation&&) = delete;
    RMGPhotonEvaporation& operator=(RMGPhotonEvaporation&&) = delete;

    /** @brief Set the number of shell electrons to @c Z if unset, then sample the cascade. */
    G4bool BreakUpChain(G4FragmentVector* products, G4Fragment* nucleus) override;

    /** @brief Same as @ref BreakUpChain, for the single-transition interface. */
    G4Fragment* EmittedFragment(G4Fragment* nucleus) override;

    /**
     * @brief Install an instance as photon evaporation of the shared excitation handler of the
     * @c PRECO model.
     *
     * @details @c G4NeutronRadCaptureHP and @c G4Evaporation take their photon evaporation from
     * this handler. Must be called after the hadronic models have been constructed and all
     * de-excitation parameters are set (this initialises the photon evaporation), but before the
     * physics tables are built (i.e. before the handler is initialised). Not covered are
     * @c G4NeutronRadCapture and the NuDEX capture model, which own their photon evaporation.
     *
     * @returns whether the instance was installed.
     */
    static bool InstallInPreCompoundHandler();

  private:

    static void SetElectronsIfMissing(G4Fragment* nucleus);
};

#endif

// vim: tabstop=2 shiftwidth=2 expandtab
