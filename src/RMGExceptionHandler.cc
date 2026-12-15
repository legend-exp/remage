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

#include "RMGExceptionHandler.hh"

#include "G4ExceptionHandler.hh"

#include "RMGLog.hh"
#include "RMGManager.hh"

bool RMGExceptionHandler::Notify(
    const char* originOfException,
    const char* exceptionCode,
    G4ExceptionSeverity severity,
    const char* description
) {

  auto code = std::string(exceptionCode);
  // the UI manager aborts batch mode, but only emits warnings. Mark them as errors accordingly.
  if (code.starts_with("UIMAN")) { severity = FatalException; }
  // a command in a macro file was not found (error code 100).
  if (code == "UIMAN0123" && std::string(description).find("(100)") != std::string::npos) {
    RMGLog::Out(RMGLog::error, RMGManager::CommandNotFoundHint());
  }

  // new warning in Geant4 11.4; sometimes happens in geometry optimization.
  if (code == "G4GeomMgr099") { severity = IgnoreTheIssue; }

  // do our remage-internal bookkeeping after changing severities.
  if (severity == JustWarning) {
    fHadWarning = true;
  } else if (severity != IgnoreTheIssue) {
    fHadError = true;
  }

  return G4ExceptionHandler::Notify(originOfException, exceptionCode, severity, description);
}

// vim: tabstop=2 shiftwidth=2 expandtab
