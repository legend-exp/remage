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

#include "RMGPhotonEvaporation.hh"

#include "G4ExcitationHandler.hh"
#include "G4Fragment.hh"
#include "G4HadronicInteractionRegistry.hh"
#include "G4VEvaporation.hh"
#include "G4VEvaporationChannel.hh"
#include "G4VPreCompoundModel.hh"

#include "RMGLog.hh"

/// \cond this triggers a sphinx error or creates weird namespaces @<long number>
namespace {
  // G4VEvaporation owns its photon-evaporation channel and keeps it in a protected member. This
  // replaces the pointer without deleting the old channel (a pointer to member formed in a derived
  // class may access protected members of the base class).
  struct EvaporationAccess : public G4VEvaporation {
      static void SetPhotonEvaporationNoDelete(G4VEvaporation* evap, G4VEvaporationChannel* pe) {
        evap->*(&EvaporationAccess::thePhotonEvaporation) = pe;
      }
  };
} // namespace
/// \endcond

void RMGPhotonEvaporation::SetElectronsIfMissing(G4Fragment* nucleus) {
  if (nucleus && nucleus->GetNumberOfElectrons() == 0) {
    nucleus->SetNumberOfElectrons(nucleus->GetZ_asInt());
  }
}

G4bool RMGPhotonEvaporation::BreakUpChain(G4FragmentVector* products, G4Fragment* nucleus) {
  SetElectronsIfMissing(nucleus);
  return G4PhotonEvaporation::BreakUpChain(products, nucleus);
}

G4Fragment* RMGPhotonEvaporation::EmittedFragment(G4Fragment* nucleus) {
  SetElectronsIfMissing(nucleus);
  return G4PhotonEvaporation::EmittedFragment(nucleus);
}

bool RMGPhotonEvaporation::InstallInPreCompoundHandler() {
  auto* preco = dynamic_cast<G4VPreCompoundModel*>(
      G4HadronicInteractionRegistry::Instance()->FindModel("PRECO")
  );
  auto* handler = preco ? preco->GetExcitationHandler() : nullptr;
  if (!handler) {
    RMGLog::Out(
        RMGLog::warning,
        "Could not find the PRECO excitation handler, internal conversion in de-excitation ",
        "gamma cascades is not restored"
    );
    return false;
  }

  // note: the getters of G4ExcitationHandler (re-)apply the de-excitation parameters and link the
  // photon evaporation of the handler to the one of its G4Evaporation.
  auto* evaporation = handler->GetEvaporation();
  auto* old_photon_evaporation = handler->GetPhotonEvaporation();
  if (!evaporation || !old_photon_evaporation ||
      evaporation->GetPhotonEvaporation() != old_photon_evaporation) {
    RMGLog::Out(
        RMGLog::warning,
        "Unexpected state of the PRECO excitation handler, internal conversion in de-excitation ",
        "gamma cascades is not restored"
    );
    return false;
  }

  // G4ExcitationHandler::SetPhotonEvaporation() deletes the old channel, which is also owned by
  // (and later deleted again by) the G4Evaporation instance. Detach it from there first.
  auto* photon_evaporation = new RMGPhotonEvaporation();
  EvaporationAccess::SetPhotonEvaporationNoDelete(evaporation, nullptr);
  // note: this is a no-op if the handler has already been initialised.
  handler->SetPhotonEvaporation(photon_evaporation);
  if (handler->GetPhotonEvaporation() != photon_evaporation) {
    EvaporationAccess::SetPhotonEvaporationNoDelete(evaporation, old_photon_evaporation);
    delete photon_evaporation;
    RMGLog::Out(
        RMGLog::warning,
        "Could not replace the photon evaporation of the PRECO excitation handler, internal ",
        "conversion in de-excitation gamma cascades is not restored"
    );
    return false;
  }
  // the G4Evaporation instance takes ownership; this also replaces its first decay channel (which
  // still points to the deleted old instance at this point).
  evaporation->SetPhotonEvaporation(photon_evaporation);
  RMGLog::Out(RMGLog::detail, "Restored internal conversion in de-excitation gamma cascades");
  return true;
}

// vim: tabstop=2 shiftwidth=2 expandtab
