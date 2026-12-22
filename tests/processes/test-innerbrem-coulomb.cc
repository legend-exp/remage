// Copyright (C) 2026 Luigi Pertoldi <https://orcid.org/0000-0002-0467-2571>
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

// Checks the inner bremsstrahlung (IB) spectrum against reference values of an independent Python
// implementation of Ivanov et al., Phys. Rev. C 90, 064608 (2014). The reference beta spectra have
// point-nucleus Fermi functions without screening, the ones here are the Geant4 ones
// (G4BetaDecayCorrections), so agreement is expected to a few %.

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

#include "CLHEP/Units/PhysicalConstants.h"
#include "CLHEP/Units/SystemOfUnits.h"
#include "G4BetaDecayCorrections.hh"
#include "G4BetaDecayType.hh"

#include "RMGInnerBremsstrahlungProcess.hh"

namespace u = CLHEP;
using IB = RMGInnerBremsstrahlungProcess;

namespace {
  int n_failed = 0;

  void check(bool ok, const std::string& what) {
    std::cout << (ok ? "ok      " : "FAILED  ") << what << "\n";
    if (!ok) n_failed++;
  }

  struct Decay {
      std::string name;
      int z_daughter;
      int a;
      double q_value; // keV
      G4BetaDecayType type;
  };

  // beta spectrum dN/dW' on a midpoint grid of total electron energies W', normalized to 1
  void beta_spectrum(const Decay& decay, std::vector<double>& W, std::vector<double>& N) {
    G4BetaDecayCorrections corrections(decay.z_daughter, decay.a);
    const double W0 = 1 + (decay.q_value * u::keV / u::electron_mass_c2);
    const int n = 4000;
    W.resize(n);
    N.resize(n);
    double sum = 0;
    for (int i = 0; i < n; i++) {
      W[i] = 1 + ((W0 - 1) * (i + 0.5) / n);
      const double p = std::sqrt((W[i] * W[i]) - 1);
      const double q = W0 - W[i];
      N[i] = p * W[i] * q * q * corrections.FermiFunction(W[i]) *
             corrections.ShapeFactor(decay.type, p, q);
      sum += N[i];
    }
    for (auto& v : N) v /= sum;
  }
} // namespace

int main() {

  // photon spectrum per decay: photon energy [keV], spectrum [1/keV/decay]
  const std::vector<std::pair<Decay, std::vector<std::array<double, 2>>>> spectra = {
      {
          {.name = "P-32", .z_daughter = 16, .a = 32, .q_value = 1710.7, .type = allowed},
          {{85.5, 2.90e-5}, {684.5, 1.00e-6}, {1368.5, 2.48e-8}},
      },
      {
          {.name = "S-35", .z_daughter = 17, .a = 35, .q_value = 167.3, .type = allowed},
          {{8.5, 3.20e-5}, {66.5, 8.05e-7}, {133.5, 1.32e-8}},
      },
      {
          {.name = "Ar-39", .z_daughter = 19, .a = 39, .q_value = 565.0, .type = uniqueFirstForbidden},
          {{28.5, 3.56e-5}, {113.5, 5.27e-6}, {226.5, 1.21e-6}, {339.5, 2.94e-7}, {452.5, 3.67e-8}},
      },
  };

  std::vector<double> W, N;
  for (const auto& [decay, points] : spectra) {
    beta_spectrum(decay, W, N);
    for (const auto& [energy, ref] : points) {
      const double omega = energy * u::keV / u::electron_mass_c2;
      double spec = 0;
      for (size_t i = 0; i < W.size(); i++) {
        spec += N[i] * IB::PhiFunction(W[i], omega, decay.z_daughter, decay.a);
      }
      spec /= u::electron_mass_c2 / u::keV;
      std::cout << decay.name << " " << energy << " keV: " << spec << " (ref. " << ref << ")\n";
      check(std::abs((spec / ref) - 1) < 0.02, "  spectrum within 2%");
    }
  }

  // photons per decay above a threshold [keV], from ComputeIBSpectrum
  const std::vector<std::pair<Decay, std::vector<std::array<double, 2>>>> yields = {
      {
          {.name = "P-32", .z_daughter = 16, .a = 32, .q_value = 1710.7, .type = allowed},
          {{10, 9.73e-3}, {100, 3.42e-3}},
      },
      {
          {.name = "S-35", .z_daughter = 17, .a = 35, .q_value = 167.3, .type = allowed},
          {{10, 3.37e-4}, {30, 9.92e-5}},
      },
      {
          {.name = "Ar-39", .z_daughter = 19, .a = 39, .q_value = 565.0, .type = uniqueFirstForbidden},
          {{10, 2.69e-3}, {30, 1.50e-3}, {100, 4.73e-4}, {200, 1.29e-4}},
      },
  };

  std::vector<double> log_omegas, cdf;
  for (const auto& [decay, points] : yields) {
    beta_spectrum(decay, W, N);
    for (const auto& [threshold, ref] : points) {
      double yield = 0;
      for (size_t i = 0; i < W.size(); i++) {
        const double energy = (W[i] - 1) * u::electron_mass_c2;
        yield += N[i] * IB::ComputeIBSpectrum(
                            energy,
                            threshold * u::keV,
                            log_omegas,
                            cdf,
                            decay.z_daughter,
                            decay.a
                        );
      }
      std::cout << decay.name << " above " << threshold << " keV: " << yield << " (ref. " << ref
                << ")\n";
      check(std::abs((yield / ref) - 1) < 0.02, "  yield within 2%");
    }
  }

  return n_failed == 0 ? 0 : 1;
}
