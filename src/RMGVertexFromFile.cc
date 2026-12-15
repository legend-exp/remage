// Copyright (C) 2024 Manuel Huber <https://orcid.org/0009-0000-5212-2999>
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

#include "RMGVertexFromFile.hh"

#include "CLHEP/Units/SystemOfUnits.h"
#include "G4RunManager.hh"
#include "G4Threading.hh"

#include "RMGLog.hh"
#include "RMGManager.hh"

RMGAnalysisReader* RMGVertexFromFile::fReader = new RMGAnalysisReader();

RMGVertexFromFile::RMGVertexFromFile() : RMGVVertexGenerator("FromFile") { this->DefineCommands(); }

void RMGVertexFromFile::OpenFile(std::string& name) {

  // reader initialization should only happen on the master thread (otherwise it will fail).
  if (!G4Threading::IsMasterThread()) return;

  auto reader = fReader->OpenFile(name, fNtupleDirectoryName, "pos");
  if (!reader) return;

  // bind the static variables once here, and only use them later.
  reader.SetNtupleDColumn("xloc", fXpos, {"nm", "um", "mm", "cm", "m"});
  reader.SetNtupleDColumn("yloc", fYpos, {"nm", "um", "mm", "cm", "m"});
  reader.SetNtupleDColumn("zloc", fZpos, {"nm", "um", "mm", "cm", "m"});

  const auto xunit = reader.GetUnit("xloc");
  const auto yunit = reader.GetUnit("yloc");
  const auto zunit = reader.GetUnit("zloc");
  if (xunit != yunit || xunit != zunit) {
    RMGLog::OutFormat(
        RMGLog::fatal,
        "position columns xloc/yloc/zloc must share the same unit, got ('{}', '{}', '{}')",
        xunit,
        yunit,
        zunit
    );
  }
}

bool RMGVertexFromFile::GenerateVertex(G4ThreeVector& vertex) {

  static const std::map<std::string, double> units =
      {{"", CLHEP::m},
       {"nm", CLHEP::nm},
       {"um", CLHEP::um},
       {"mm", CLHEP::mm},
       {"cm", CLHEP::cm},
       {"m", CLHEP::m}};

  auto reader = fReader->GetLockedReader();

  if (!reader) {
    RMGLog::Out(RMGLog::error, "Ntuple named 'pos' could not be found in input file!");
    vertex = RMGVVertexGenerator::kDummyPrimaryPosition;
    return false;
  }

  fXpos = fYpos = fZpos = NAN; // initialize sentinel values.

  if (!reader.GetNtupleRow()) {
    RMGLog::Out(RMGLog::error, "No more vertices available in input file!");
    vertex = RMGVVertexGenerator::kDummyPrimaryPosition;
    return false;
  }

  // copy the needed data to locals and end the critical section before creating the vertex.
  const double xpos = fXpos, ypos = fYpos, zpos = fZpos;
  const auto unit_name = reader.GetUnit("xloc");
  reader.unlock();

  // check for NaN sentinel values - i.e. non-existing columns (there is no error message).
  if (std::isnan(xpos) || std::isnan(ypos) || std::isnan(zpos)) {
    RMGLog::Out(RMGLog::error, "At least one of the columns does not exist");
    vertex = RMGVVertexGenerator::kDummyPrimaryPosition;
    return false;
  }

  vertex = G4ThreeVector{xpos, ypos, zpos} * units.at(unit_name);
  return true;
}

void RMGVertexFromFile::BeginOfRunAction(const G4Run*) {

  if (!G4Threading::IsMasterThread()) return;

  auto reader = fReader->GetLockedReader();
  if (!reader) {
    RMGLog::Out(RMGLog::fatal, "vertex file '", fReader->GetFileName(), "' not found or in wrong format");
  }

  // in the mzultiprocessing-mode we get here with an offset on the main thread.
  size_t start_event = RMGManager::Instance()->GetProcessNumberOffset() *
                       G4RunManager::GetRunManager()->GetNumberOfEventsToBeProcessed();
  reader.Seek(start_event);
}

void RMGVertexFromFile::EndOfRunAction(const G4Run*) {

  if (!G4Threading::IsMasterThread()) return;

  fReader->CloseFile();
}

void RMGVertexFromFile::DefineCommands() {

  fMessenger = std::make_unique<G4GenericMessenger>(
      this,
      "/RMG/Generator/Confinement/FromFile/",
      "Commands for controlling reading event vertex positions from file. "
      "Available after /RMG/Generator/Confine FromFile."
  );

  fMessenger->DeclareMethod("FileName", &RMGVertexFromFile::OpenFile)
      .SetGuidance(
          "Set name of the file containing vertex positions for the next run. See the "
          "documentation for a specification of the format."
      )
      .SetParameterName("filename", false)
      .SetStates(G4State_PreInit, G4State_Idle);

  fMessenger->DeclareProperty("NtupleDirectory", fNtupleDirectoryName)
      .SetGuidance("Change the default input directory/group for ntuples.")
      .SetGuidance("note: this option only has an effect for LH5 or HDF5 input files.")
      .SetGuidance(std::string("Uses \"") + fNtupleDirectoryName + "\" by default")
      .SetParameterName("nt_directory", false)
      .SetDefaultValue(fNtupleDirectoryName)
      .SetStates(G4State_PreInit, G4State_Idle);
}
