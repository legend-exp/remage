// Copyright (C) 2025 Manuel Huber <https://orcid.org/0009-0000-5212-2999>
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

#include "RMGVertexFromPoint.hh"

#include "CLHEP/Units/SystemOfUnits.h"

RMGVertexFromPoint::RMGVertexFromPoint() : RMGVVertexGenerator("FromPoint") {
  this->DefineCommands();
}

void RMGVertexFromPoint::DefineCommands() {

  fMessenger = std::make_unique<G4GenericMessenger>(
      this,
      "/RMG/Generator/Confinement/FromPoint/",
      "Commands for controlling vertex positions at fixed point. "
      "Available after /RMG/Generator/Confine FromPoint."
  );

  fMessenger->DeclareProperty("Position", fVertex)
      .SetGuidance("Set the fixed vertex position.")
      .SetParameterName("pos", false)
      .SetStates(G4State_PreInit, G4State_Idle);
}
