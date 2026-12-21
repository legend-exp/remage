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

#include "RMGRunAction.hh"

#include <charconv>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <fmt/chrono.h>
#include <limits>
#include <map>
#include <random>
#include <string_view>
#include <system_error>
#include <typeinfo>
#include <unistd.h>

#include "G4AnalysisManager.hh"
#include "G4AnalysisUtilities.hh"
#include "G4AutoLock.hh"
#include "G4Run.hh"
#include "G4RunManager.hh"

#include "RMGConfig.hh"
#if RMG_HAS_HDF5
#include "RMGConvertLH5.hh"
#endif
#include "RMGEventAction.hh"
#include "RMGGermaniumOutputScheme.hh"
#include "RMGIpc.hh"
#include "RMGLog.hh"
#include "RMGManager.hh"
#include "RMGMasterGenerator.hh"
#include "RMGOpticalOutputScheme.hh"
#include "RMGOutputManager.hh"
#include "RMGRun.hh"
#include "RMGTools.hh"
#include "RMGVGenerator.hh"

G4Run* RMGRunAction::GenerateRun() {
  fRMGRun = new RMGRun();
  return fRMGRun;
}

RMGRunAction::RMGRunAction(bool persistency) : fIsPersistencyEnabled(persistency) {}

RMGRunAction::RMGRunAction(RMGMasterGenerator* gene, bool persistency)
    : fIsPersistencyEnabled(persistency), fRMGMasterGenerator(gene) {}

// called at the begin of the run action.
void RMGRunAction::SetupAnalysisManager() {
  if (fIsAnaManInitialized) return;
  fIsAnaManInitialized = true;

  auto rmg_man = RMGOutputManager::Instance();
  auto det_cons = RMGManager::Instance()->GetDetectorConstruction();
  if (det_cons->GetAllActiveOutputSchemes().empty()) {
    rmg_man->EnablePersistency(false);
    fIsPersistencyEnabled = false;
  }

  RMGLog::Out(RMGLog::debug, "Setting up analysis manager");

  auto ana_man = G4AnalysisManager::Instance();

  // otherwise the ntuples get placed in /default_ntuples (at least with HDF5 output)
  ana_man->SetNtupleDirectoryName(rmg_man->GetOutputNtupleDirectory());

  // inform downstream consumers about the ntuples directory and the group the output is stored in
  if (this->IsMaster()) {
    RMGIpc::SendIpcNonBlocking(
        RMGIpc::CreateMessage("ntuple_output_directory", rmg_man->GetOutputNtupleDirectory())
    );
    if (!rmg_man->GetOutputGroup().empty()) {
      RMGIpc::SendIpcNonBlocking(RMGIpc::CreateMessage("output_group", rmg_man->GetOutputGroup()));
    }
  }

  if (RMGLog::GetLogLevel() <= RMGLog::debug) ana_man->SetVerboseLevel(10);
  else ana_man->SetVerboseLevel(0);

  // Reject configurations in which two active output schemes decide the stacking fate of the same
  // particle.
  std::map<int, const RMGVOutputScheme*> claimed_by;
  for (const auto& oscheme : det_cons->GetAllActiveOutputSchemes()) {
    for (const int pdg : oscheme->GetClaimedParticles()) {
      const auto [it, inserted] = claimed_by.emplace(pdg, oscheme.get());
      if (!inserted) {
        const RMGVOutputScheme& existing = *it->second;
        const RMGVOutputScheme& current = *oscheme;
        RMGLog::Out(
            RMGLog::fatal,
            "output schemes '",
            typeid(existing).name(),
            "' and '",
            typeid(current).name(),
            "' both act on particles with PDG code ",
            pdg,
            ". They cannot be combined for the same particle - restrict one of them to other "
            "particles."
        );
      }
    }
  }

  // do it only for activated detectors
  for (const auto& oscheme : det_cons->GetAllActiveOutputSchemes()) {
    fOutputDataFields.emplace_back(oscheme);

    oscheme->SetNtuplePerDetector(rmg_man->GetOutputNtuplePerDetector());
    oscheme->SetNtupleUseVolumeName(rmg_man->GetOutputNtupleUseVolumeName());
    oscheme->AssignOutputNames(ana_man);
  }
}

// called before opening the output file of each run, on each thread.
void RMGRunAction::SetupCompressionLevel() {
  auto rmg_man = RMGOutputManager::Instance();
  auto ana_man = G4AnalysisManager::Instance();

  // priority: macro command, then environment variable, then the automatic choice.
  int level = rmg_man->GetOutputCompressionLevel();
  const char* level_env = std::getenv("RMG_OUTPUT_COMPRESSION_LEVEL");
  if (level == -1 && level_env && *level_env != '\0') {
    const std::string_view level_str(level_env);
    auto [ptr, ec] = std::from_chars(level_str.data(), level_str.data() + level_str.size(), level);
    if (ec != std::errc() || ptr != level_str.data() + level_str.size() || level < -1 || level > 9) {
      RMGLog::Out(
          RMGLog::fatal,
          "Invalid RMG_OUTPUT_COMPRESSION_LEVEL='",
          level_env,
          "', expected an integer from -1 to 9"
      );
    }
  }

  // compression in threaded mode is slow due to locking in HDF5. Skip it for LH5 files that the
  // python wrapper rewrites anyway.
  auto ext = fCurrentOutputFile.original.extension();
  if (level == -1 && rmg_man->GetOutputIsRewritten() &&
      !RMGManager::Instance()->IsExecSequential() && (ext == ".lh5" || ext == ".LH5")) {
    level = 0;
  }

  if (level > -1) {
    if (!fG4CompressionLevel) fG4CompressionLevel = ana_man->GetCompressionLevel();
    ana_man->SetCompressionLevel(level);
  } else if (fG4CompressionLevel) {
    // restore the previous setting after an override in an earlier run.
    ana_man->SetCompressionLevel(*fG4CompressionLevel);
    fG4CompressionLevel.reset();
  }
}

void RMGRunAction::BeginOfRunAction(const G4Run*) {

  RMGLog::OutDev(RMGLog::debug, "Start of run action");

  auto rmg_man = RMGOutputManager::Instance();

  if (fIsPersistencyEnabled) this->SetupAnalysisManager();

  if (!rmg_man->HasOutputFileName()) {
    rmg_man->EnablePersistency(false);
    fIsPersistencyEnabled = false;
  }

  // Check again, SetupAnalysisManager might have modified fIsPersistencyEnabled.
  if (fIsPersistencyEnabled) {
    fCurrentOutputFile = BuildOutputFile();

    // check if the directory actually exists and is writable.
    auto parent_path = fs::absolute(fCurrentOutputFile.tmp).parent_path();
    if (!fs::is_directory(parent_path) || access(parent_path.string().c_str(), W_OK | X_OK) != 0) {
      RMGLog::Out(
          RMGLog::fatal,
          "Output file parent directory ",
          parent_path.string(),
          " does not exist or is not writable."
      );
    }

    this->SetupCompressionLevel();

    auto ana_man = G4AnalysisManager::Instance();
    auto fn = fCurrentOutputFile.tmp.string();

    // ntuple merging is only supported for some file types. Unfortunately, the function to
    // check for this capability is private, so we have to replicate this here. Also it can only be
    // called after opening the file, when setting the flag does not work any more :-(
    auto file_type = fCurrentOutputFile.tmp.extension();
    if (file_type != ".csv" && file_type != ".CSV" && file_type != ".xml" && file_type != ".XML" &&
        file_type != ".hdf5" && file_type != ".HDF5") {
      ana_man->SetNtupleMerging(!RMGManager::Instance()->IsExecSequential());
    }

    if (this->IsMaster()) {
      std::string orig_fn;
      if (fCurrentOutputFile.tmp != fCurrentOutputFile.original)
        orig_fn = " (for " + fCurrentOutputFile.original.string() + ")";
      RMGLog::Out(RMGLog::summary, "Opening output file: ", fn, orig_fn);
    }
    if (fCurrentOutputFile.tmp != fCurrentOutputFile.original && std::filesystem::exists(fn)) {
      RMGLog::Out(RMGLog::fatal, "Temporary file ", fn, " already exists?");
    }

    // notify wrapper about temp files created on master or worker threads.
    auto orig_file_type = fCurrentOutputFile.original.extension();
    if (fCurrentOutputFile.tmp != fCurrentOutputFile.original &&
        (orig_file_type == ".lh5" || orig_file_type == ".LH5")) {
      auto worker_tmp = GetWorkerTmpPath(fCurrentOutputFile.tmp, "hdf5");
      RMGIpc::SendIpcNonBlocking(RMGIpc::CreateMessage("tmpfile", worker_tmp));
    }

    auto success = ana_man->OpenFile(fn);

    // If opening failed, disable persistency.
    if (!success) {
      if (this->IsMaster()) RMGLog::Out(RMGLog::fatal, "Failed opening output file ", fn);
    }
  }

  if (!fIsPersistencyEnabled && this->IsMaster()) {
    const bool has_detectors = !RMGManager::Instance()
                                    ->GetDetectorConstruction()
                                    ->GetAllActiveOutputSchemes()
                                    .empty();
    if (!has_detectors && rmg_man->HasOutputFileName()) {
      RMGLog::Out(
          RMGLog::summary,
          "No output is written to ",
          rmg_man->GetOutputFileName(),
          ": no detector is registered. Register detectors with "
          "/RMG/Geometry/RegisterDetector before /run/initialize."
      );
    }
    // Warn user if persistency is disabled if there are detectors defined.
    auto level = RMGLog::summary;
    if (has_detectors && !rmg_man->HasOutputFileNameNone()) level = RMGLog::warning;
    RMGLog::Out(level, "Object persistency disabled");
  }

  for (const auto& oscheme : GetAllOutputDataFields()) { oscheme->BeginOfRunAction(fRMGRun); }

  if (fRMGMasterGenerator) {
    if (fRMGMasterGenerator->GetVertexGenerator()) {
      fRMGMasterGenerator->GetVertexGenerator()->BeginOfRunAction(fRMGRun);
    }
    if (fRMGMasterGenerator->GetGenerator()) {
      fRMGMasterGenerator->GetGenerator()->BeginOfRunAction(fRMGRun);
    }
  }

  // save start time for future
  fRMGRun->SetStartTime(std::chrono::system_clock::now());

  if (this->IsMaster()) {
    const time_t start_time = std::chrono::system_clock::to_time_t(fRMGRun->GetStartTime());
    tm local_start_time{};

    RMGLog::OutFormat(
        RMGLog::summary,
        "Starting run nr. {:d}. Current local time is {:%d-%m-%Y %H:%M:%S %Z}",
        fRMGRun->GetRunID(),
        *::localtime_r(&start_time, &local_start_time)
    );

    RMGLog::OutFormat(
        RMGLog::summary,
        "Number of events to be processed: {:d}",
        fRMGRun->GetNumberOfEventToBeProcessed()
    );
  }

  auto g4manager = G4RunManager::GetRunManager();
  auto tot_events = g4manager->GetNumberOfEventsToBeProcessed();

  fCurrentPrintModulo = RMGManager::Instance()->GetPrintModulo();
  if (fCurrentPrintModulo <= 0 and tot_events >= 100) fCurrentPrintModulo = tot_events / 10;
  else if (tot_events < 100) fCurrentPrintModulo = 100;

  int proc_num = RMGManager::Instance()->GetProcessNumberOffset();
  auto evtid_offset = static_cast<int64_t>(proc_num) * tot_events;
  // the evtid is stored as a 32-bit integer in the output.
  auto max_evtid = evtid_offset + tot_events - 1;
  if (this->IsMaster() && max_evtid > std::numeric_limits<int>::max()) {
    RMGLog::OutFormat(
        RMGLog::fatal,
        "The largest event ID of this run ({:d} = process {:d} x {:d} events + {:d}) exceeds the "
        "maximum of the 32-bit evtid column ({:d}). The stored evtid values will overflow and "
        "become negative. Reduce the number of events per process or the number of processes",
        max_evtid,
        proc_num,
        tot_events,
        tot_events - 1,
        std::numeric_limits<int>::max()
    );
  }
  for (auto& oscheme : fOutputDataFields) {
    oscheme->SetEventIDOffset(static_cast<int>(evtid_offset));
  }
}

void RMGRunAction::EndOfRunAction(const G4Run*) {

  RMGLog::OutDev(RMGLog::debug, "End of run action");

  // report some stats
  int n_ev = fRMGRun->GetNumberOfEvent();
  if (this->IsMaster()) {
    auto time_now = std::chrono::system_clock::now();
    const time_t end_time = std::chrono::system_clock::to_time_t(time_now);
    tm local_end_time{};

    int n_ev_requested = fRMGRun->GetNumberOfEventToBeProcessed();

    RMGLog::OutFormat(
        RMGLog::summary,
        "Run nr. {:d} completed. {:d} events simulated. Current local time is {:%d-%m-%Y %H:%M:%S "
        "%Z}",
        fRMGRun->GetRunID(),
        n_ev,
        *::localtime_r(&end_time, &local_end_time)
    );
    if (n_ev != n_ev_requested) {
      RMGLog::OutFormat(
          RMGLog::warning,
          "Run nr. {:d} only simulated {:d} events, out of {:d} events requested!",
          fRMGRun->GetRunID(),
          n_ev,
          n_ev_requested
      );
    }

    auto start_time = fRMGRun->GetStartTime();
    auto tot_elapsed_s = std::chrono::duration_cast<std::chrono::seconds>(time_now - start_time).count();
    auto elapsed = RMGTools::BreakDownElapsedTime(tot_elapsed_s);

    RMGLog::OutFormat(
        RMGLog::summary,
        "Stats: run time was {:d} days, {:d} hours, {:d} minutes and {:d} seconds",
        elapsed.days,
        elapsed.hours,
        elapsed.minutes,
        elapsed.seconds
    );

    auto total_sec_hres = (double)std::chrono::duration<double>(time_now - fRMGRun->GetStartTime())
                              .count();

    if (n_ev > 0) {
      RMGLog::OutFormat(
          RMGLog::summary,
          "Stats: average event processing time was {:.5g} seconds/event = {:.5g} events/second",
          total_sec_hres / n_ev,
          n_ev / total_sec_hres
      );
    }

    if (n_ev < 100)
      RMGLog::Out(RMGLog::summary, "Stats: Event processing time might be inaccurate");
  }

  if (fRMGMasterGenerator) {
    if (fRMGMasterGenerator->GetVertexGenerator()) {
      fRMGMasterGenerator->GetVertexGenerator()->EndOfRunAction(fRMGRun);
    }
    if (fRMGMasterGenerator->GetGenerator()) {
      fRMGMasterGenerator->GetGenerator()->EndOfRunAction(fRMGRun);
    }
  }

  auto oschemes = GetAllOutputDataFields();
  for (const auto& oscheme : oschemes) { oscheme->EndOfRunAction(fRMGRun); }

  if (fIsPersistencyEnabled) {
    G4AnalysisManager::Instance()->Write();
    G4AnalysisManager::Instance()->CloseFile();

    PostprocessOutputFile(n_ev);
  }
}

// Geant4 cannot handle LH5 files by default, and there is also no way to teach it another file
// extension. So if the user specifies a LH5 file as output, we have to create a temporary file
// with a hdf5 extensions. Later, we will rename it.

RMGRunAction::OutputFilePaths RMGRunAction::BuildOutputFile() const {
  auto rmg_man = RMGOutputManager::Instance();

  if (!rmg_man->HasOutputFileName()) { RMGLog::OutDev(RMGLog::fatal, "tried to open file 'none'"); }

  // TODO: realpath
  auto path = fs::path(rmg_man->GetOutputFileName());
  // In multi-processing mode, add a suffix to the (main) output file name.
  if (RMGManager::Instance()->IsMultiProcessing()) {
    path = path.replace_filename(
        path.stem().string() + "_p" +
        std::to_string(RMGManager::Instance()->GetProcessNumberOffset()) + path.extension().string()
    );
  }
  auto path_for_overwrite = fs::path(GetWorkerTmpPath(path, path.extension().string()));
  if (fs::exists(path_for_overwrite) && !rmg_man->GetOutputOverwriteFiles() &&
      !rmg_man->GetOutputAppendToFiles()) {
    RMGLog::Out(
        RMGLog::fatal,
        "Output file ",
        path_for_overwrite.string(),
        " already exists. Pass -w/--overwrite to replace it or -a/--append to add to it."
    );
  }

  auto ext = path.extension();
  if (ext == ".lh5" || ext == ".LH5") {
#if !RMG_HAS_HDF5
    RMGLog::Out(RMGLog::fatal, "HDF5 and LH5 support is not available!");
#endif
    std::uniform_int_distribution<int> dist(10000, 99999);
    std::random_device rd;

    std::string new_fn = ".rmg-tmp-" + std::to_string(dist(rd)) + "." + path.stem().string() +
                         ".hdf5";
    auto new_path = path.parent_path() / new_fn;
    return OutputFilePaths{.tmp = new_path, .original = path};
  }
  return OutputFilePaths{.tmp = path, .original = path};
}

/// \cond this creates weird namespaces @<long number>
namespace {
  G4Mutex RMGConvertLH5Mutex = G4MUTEX_INITIALIZER;
}
/// \endcond

void RMGRunAction::PostprocessOutputFile([[maybe_unused]] int number_of_primaries) const {

  if (fCurrentOutputFile.tmp == fCurrentOutputFile.original && fs::exists(fCurrentOutputFile.tmp)) {
    RMGIpc::SendIpcNonBlocking(RMGIpc::CreateMessage("output", fCurrentOutputFile.tmp));
    return;
  }

  // we need the main output file in the python wrapper.
  if (this->IsMaster()) {
    RMGIpc::SendIpcNonBlocking(
        RMGIpc::CreateMessage("output_main", RMGOutputManager::Instance()->GetOutputFileName())
    );
  }

  // HDF5 C++ might not be thread-safe?
  G4AutoLock l(&RMGConvertLH5Mutex);

  auto worker_tmp = GetWorkerTmpPath(fCurrentOutputFile.tmp, "hdf5");
  auto worker_lh5 = GetWorkerTmpPath(fCurrentOutputFile.original, "lh5");

  if (fs::exists(worker_tmp)) {
    RMGIpc::SendIpcNonBlocking(RMGIpc::CreateMessage("output", worker_lh5));
  }

  if (!fs::exists(worker_tmp)) {
    if (!this->IsMaster() || RMGManager::Instance()->IsExecSequential()) {
      RMGLog::Out(
          RMGLog::error,
          "Temporary output file ",
          worker_tmp.string(),
          " not found for conversion."
      );
    }
    return;
  }

#if RMG_HAS_HDF5
  auto rmg_man = RMGOutputManager::Instance();
  // note: do not do a dry-run here, as it takes a lot of memory.
  auto result = RMGConvertLH5::ConvertToLH5(
      worker_tmp.string(),
      rmg_man->GetOutputNtupleDirectory(),
      rmg_man->GetAuxNtupleNames(),
      rmg_man->GetNtupleIDs(),
      false,
      false,
      number_of_primaries,
      rmg_man->GetOutputGroup()
  );
  if (!result) {
    RMGLog::Out(
        RMGLog::error,
        "Conversion of output file ",
        worker_tmp.string(),
        " to LH5 failed. Data is potentially corrupted."
    );
    return;
  }

  // if we are adding to the output file, keep the objects it already contains, so that for
  // example simulations with a different output group can be added to it.
  if (rmg_man->GetOutputAppendToFiles() && fs::exists(worker_lh5)) {
    RMGLog::Out(RMGLog::detail, "Adding output to the existing file ", worker_lh5.string());
    if (!RMGConvertLH5::CopyMissingObjects(worker_lh5.string(), worker_tmp.string())) {
      RMGLog::Out(
          RMGLog::error,
          "Copying existing objects from ",
          worker_lh5.string(),
          " to ",
          worker_tmp.string(),
          " to LH5 failed. Data is potentially corrupted."
      );
      return;
    }
  }
#else
  RMGLog::OutDev(RMGLog::fatal, "HDF5 and LH5 support is not available!");
#endif

  try {
    fs::rename(worker_tmp, worker_lh5);
    RMGLog::Out(RMGLog::detail, "Moved output file ", worker_tmp.string(), " to ", worker_lh5.string());
  } catch (const fs::filesystem_error& e) {
    RMGLog::Out(
        RMGLog::error,
        "Moving output file ",
        worker_tmp.string(),
        " to ",
        worker_lh5.string(),
        " failed: ",
        e.what()
    );
  }
}

fs::path RMGRunAction::GetWorkerTmpPath(fs::path path, std::string extension) const {
  return {G4Analysis::GetTnFileName(path.string(), extension)};
}

// vim: tabstop=2 shiftwidth=2 expandtab
