// Copyright (C) 2026 Luigi Pertoldi <https://orcid.org/0000-0002-0467-2571>
//
// This program is free software: you can redistribute it and/or modify it under
// the terms of the GNU Lesser General Public License as published by the Free
// Software Foundation, either version 3 of the License, or (at your option) any
// later version.
//
// This program is distributed in the hope that it will be useful, but WITHOUT
// ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
// FOR A PARTICULAR PURPOSE. See the GNU Lesser General Public License for more
// details.
//
// You should have received a copy of the GNU General Public License along with
// this program.  If not, see <https://www.gnu.org/licenses/>.

#include <filesystem>
#include <fstream>
#include <string>

#include "G4Box.hh"
#include "G4LogicalSkinSurface.hh"
#include "G4LogicalVolume.hh"
#include "G4Material.hh"
#include "G4MaterialPropertiesTable.hh"
#include "G4NistManager.hh"
#include "G4OpticalSurface.hh"
#include "G4PVPlacement.hh"
#include "G4SystemOfUnits.hh"

#include "RMGConfig.hh"
#include "RMGDefaultCli.hh"
#include "RMGHardware.hh"
#include "RMGLog.hh"
#include "RMGManager.hh"

#include "CLI/CLI.hpp"

#if RMG_HAS_GDML
#include "G4GDMLParser.hh"
#endif

namespace fs = std::filesystem;

// Two identical halves side by side along x. Each half is a box of liquid argon (scintillator)
// in a silicon shell (optical detector), with a germanium box at the center and a thin lead plate
// (calorimeter) next to it.
class RMGExampleGeometry : public RMGHardware {
  public:

    G4VPhysicalVolume* DefineGeometry() override {

      auto nist = G4NistManager::Instance();

      // liquid argon with simplified optical properties. Photon energies in eV, 128 nm = 9.69 eV.
      auto lar = new G4Material("liquid_argon", 1.390 * g / cm3, 1, kStateLiquid, 88.8 * kelvin);
      lar->AddElement(nist->FindOrBuildElement("Ar"), 1);

      auto lar_mpt = new G4MaterialPropertiesTable();
      lar_mpt->AddProperty(
          "RINDEX",
          {1.9 * eV, 6.2 * eV, 8.86 * eV, 9.69 * eV, 10.33 * eV, 11.07 * eV},
          {1.225, 1.25, 1.32, 1.36, 1.42, 1.90}
      );
      lar_mpt->AddProperty(
          "RAYLEIGH",
          {1.9 * eV, 6.2 * eV, 9.69 * eV, 11.07 * eV},
          {2400 * m, 10 * m, 0.9 * m, 0.03 * m}
      );
      lar_mpt->AddProperty("ABSLENGTH", {1.9 * eV, 11.07 * eV}, {190 * m, 0.5 * m});
      // emission spectrum around 128 nm, the same for the singlet and triplet components.
      const std::vector<double> em_energy = {9.40 * eV, 9.55 * eV, 9.69 * eV, 9.83 * eV, 9.98 * eV};
      const std::vector<double> em_intensity = {0, 0.5, 1, 0.5, 0};
      lar_mpt->AddProperty("SCINTILLATIONCOMPONENT1", em_energy, em_intensity);
      lar_mpt->AddProperty("SCINTILLATIONCOMPONENT2", em_energy, em_intensity);
      lar_mpt->AddConstProperty("SCINTILLATIONTIMECONSTANT1", 5.95 * ns);
      lar_mpt->AddConstProperty("SCINTILLATIONTIMECONSTANT2", 1.16 * us);
      lar_mpt->AddConstProperty("RESOLUTIONSCALE", 1);
      // number of photons as a function of the deposited energy, for each particle type, and the
      // fraction of the singlet (1) and triplet (2) components. The yield is 100 photons/MeV for
      // electrons, about 400 times less than in real liquid argon, to keep the run fast.
      struct ParticleYield {
          std::string particle;
          double photons_per_mev, singlet;
      };
      for (
          const auto& p : std::vector<
              ParticleYield>{{"ELECTRON", 100, 0.23}, {"ALPHA", 70, 1}, {"ION", 30, 0.75}, {"PROTON", 80, 0.23}}) {
        lar_mpt->AddProperty(
            p.particle + "SCINTILLATIONYIELD",
            {1 * eV, 10 * MeV},
            {p.photons_per_mev * 1e-6, p.photons_per_mev * 10}
        );
        lar_mpt->AddConstProperty(p.particle + "SCINTILLATIONYIELD1", p.singlet);
        lar_mpt->AddConstProperty(p.particle + "SCINTILLATIONYIELD2", 1 - p.singlet);
      }
      lar->SetMaterialPropertiesTable(lar_mpt);

      // photons that reach the silicon are detected with an efficiency of 1.
      auto sipm_surface = new G4OpticalSurface("surface_to_sipm", unified, ground, dielectric_metal);
      auto sipm_mpt = new G4MaterialPropertiesTable();
      sipm_mpt->AddProperty("EFFICIENCY", {1 * eV, 10 * eV}, {1, 1});
      sipm_mpt->AddProperty("REFLECTIVITY", {1 * eV, 10 * eV}, {0, 0});
      sipm_surface->SetMaterialPropertiesTable(sipm_mpt);

      // G4Box takes half lengths.
      auto world_l = new G4LogicalVolume(
          new G4Box("world", 1 * m, 1 * m, 1 * m),
          nist->FindOrBuildMaterial("G4_Galactic"),
          "world"
      );
      auto world_p = new G4PVPlacement(nullptr, {}, world_l, "world", nullptr, false, 0);

      auto det_l = new G4LogicalVolume(
          new G4Box("det", 5 * cm, 25 * cm, 25 * cm),
          nist->FindOrBuildMaterial("G4_Ge"),
          "det"
      );
      auto calo_l = new G4LogicalVolume(
          new G4Box("calo", 2.5 * mm, 15 * cm, 15 * cm),
          nist->FindOrBuildMaterial("G4_Pb"),
          "calo"
      );
      auto optdet_s = new G4Box("optdet", 26 * cm, 51 * cm, 51 * cm);
      auto scint_s = new G4Box("scint", 25 * cm, 50 * cm, 50 * cm);

      for (int i : {1, 2}) {
        const auto n = std::to_string(i);
        const double side = i == 1 ? -1 : +1;

        auto optdet_l = new G4LogicalVolume(optdet_s, nist->FindOrBuildMaterial("G4_Si"), "optdet" + n);
        new G4PVPlacement(nullptr, {side * 270 * mm, 0, 0}, optdet_l, "optdet" + n, world_l, false, 0);
        new G4LogicalSkinSurface("surface_sipm" + n, optdet_l, sipm_surface);

        auto scint_l = new G4LogicalVolume(scint_s, lar, "scint" + n);
        new G4PVPlacement(nullptr, {}, scint_l, "scint" + n, optdet_l, false, 0);

        new G4PVPlacement(nullptr, {}, det_l, "det" + n, scint_l, false, 0);
        // the lead plates sit on the side of the germanium facing the center of the world.
        new G4PVPlacement(nullptr, {-side * 100 * mm, 0, 0}, calo_l, "calo" + n, scint_l, false, 0);
      }

      return world_p;
    }
};

const std::string example_macro = R"(# Register the detectors: type, physical volume name, unique id.
/RMG/Geometry/RegisterDetector Germanium det1 11
/RMG/Geometry/RegisterDetector Germanium det2 12
/RMG/Geometry/RegisterDetector Scintillator scint1 1
/RMG/Geometry/RegisterDetector Scintillator scint2 2
/RMG/Geometry/RegisterDetector Optical optdet1 101
/RMG/Geometry/RegisterDetector Optical optdet2 102
/RMG/Geometry/RegisterDetector Calorimeter calo1 1001
/RMG/Geometry/RegisterDetector Calorimeter calo2 1002

# Track optical photons and store the history of all particles.
/RMG/Processes/OpticalPhysics true
/RMG/Output/ActivateOutputScheme Track

# Name the output tables after the detector volumes, not the unique ids.
/RMG/Output/NtupleUseVolumeName true

/run/initialize

# Store optional output: track ids and particle velocities of the steps in germanium and
# scintillator, detection positions of optical photons and the primary particles of each event.
/RMG/Output/Germanium/StoreTrackID true
/RMG/Output/Germanium/StoreParticleVelocities true
/RMG/Output/Scintillator/StoreTrackID true
/RMG/Output/Scintillator/StoreParticleVelocities true
/RMG/Output/Optical/StorePosition true
/RMG/Output/Vertex/StorePrimaryParticleInformation true

# Decays of K42 at rest, uniformly distributed in the liquid argon.
/RMG/Generator/Confine Volume
/RMG/Generator/Confinement/Physical/AddVolume scint1
/RMG/Generator/Confinement/Physical/AddVolume scint2

/RMG/Generator/Select GPS
/gps/particle ion
/gps/ion 19 42
/gps/energy 0 keV
/gps/ang/type iso

/run/beamOn 1000
)";

class RMGExampleCli : public RMGDefaultCli {
  public:

    void SetupCli(CLI::App& app) override {
      RMGDefaultCli::SetupCli(app);
      app.description(
          "remage-example: run a small simulation with a geometry built into remage. Use it to "
          "check an installation, to look at the output format, or as a starting point for your "
          "own simulation.\n\n"
          "The geometry has two identical halves. Each is a box of liquid argon (registered as a "
          "scintillator detector) in a silicon shell (optical detector), with a germanium box "
          "(germanium detector) and a thin lead plate (calorimeter) inside.\n\n"
          "The built-in macro simulates 1000 decays of K-42 at rest in the liquid argon, with "
          "optical physics on, the Track output scheme activated and optional output stored "
          "(track ids, particle velocities, optical photon positions and primary particles). The "
          "output tables are named after the detector volumes (stp/det1, stp/scint1, "
          "stp/optdet1, stp/calo1, ...). The run takes a few seconds.\n\n"
          "remage-example accepts the same options as remage, except -g. Macros given on the "
          "command line replace the built-in macro. To change the geometry, write it and the "
          "macro to a directory with --write-inputs and run them with remage:\n\n"
          "  remage-example --write-inputs example/\n"
          "  remage -g example/example.gdml -o output.lh5 -- example/example.mac"
      );
      app.remove_option(app.get_option("--gdml-files"));
      app.add_option(
             "--write-inputs",
             write_inputs,
             "Write the built-in geometry (example.gdml) and macro (example.mac) to DIR and exit"
      )
          ->type_name("DIR");
    }

    void SetupGeometry(RMGManager& manager) override {
      manager.SetUserInit(new RMGExampleGeometry());
    }

    void SetupMacros(RMGManager& manager) override {
      RMGDefaultCli::SetupMacros(manager);
      if (macros.empty() && !interactive) manager.IncludeMacroFile(example_macro);
    }

    void WriteInputs() {
      // with -P, only the first process writes the files.
      if (proc_num_offset > 0) return;
      fs::create_directories(write_inputs);
      const auto gdml = fs::path(write_inputs) / "example.gdml";
      const auto mac = fs::path(write_inputs) / "example.mac";
      for (const auto& f : {gdml, mac}) {
        if (!fs::exists(f)) continue;
        if (!overwrite_output) {
          RMGLog::OutFormat(
              RMGLog::fatal,
              "File {} already exists. Pass -w/--overwrite to replace it.",
              f.string()
          );
        }
        fs::remove(f);
      }

#if RMG_HAS_GDML
      RMGExampleGeometry geometry;
      G4GDMLParser parser;
      // do not append pointer addresses to the volume names, so that the macro still works.
      parser.Write(gdml.string(), geometry.DefineGeometry(), false);
#else
      RMGLog::Out(RMGLog::fatal, "--write-inputs needs remage built with GDML support");
#endif
      std::ofstream(mac) << example_macro;

      RMGLog::OutFormat(
          RMGLog::summary,
          "Run them with: remage -g {} -o output.lh5 -- {}",
          gdml.string(),
          mac.string()
      );
    }

    std::string write_inputs;
};

int main(int argc, char** argv) {

  RMGExampleCli app;
  app.ParseCliArgs(argc, argv);
  app.SetupLoggingAndIpc();
  if (!app.write_inputs.empty()) {
    app.WriteInputs();
    return 0;
  }
  return app.RunSimulation(argc, argv);
}

// vim: tabstop=2 shiftwidth=2 expandtab
