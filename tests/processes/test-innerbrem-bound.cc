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

// The inner bremsstrahlung process first compares the random number with EmissionProbabilityBound,
// and integrates the spectrum only below it. This is unbiased only if the bound is never below
// the probability from ComputeIBSpectrum.

#include <algorithm>
#include <cmath>
#include <iostream>
#include <vector>

#include "CLHEP/Units/SystemOfUnits.h"

#include "RMGInnerBremsstrahlungProcess.hh"

namespace u = CLHEP;

int main() {
  std::vector<double> log_omegas, cdf;
  double worst = 0;
  int n_checked = 0;

  // daughter nuclei of beta- (Z > 0) and beta+ (Z < 0) decays
  for (int z : {1, 3, 10, 19, 40, 60, 83, 100, -1, -10, -30, -60, -90}) {
    const int a = std::max(3, (2 * std::abs(z)) + 1);
    for (double cut : {10 * u::eV, 250 * u::eV, 2 * u::keV, 20 * u::keV, 200 * u::keV, 2 * u::MeV}) {
      // electron kinetic energies from just above the cut to 30 MeV, equally spaced in ln(energy)
      const int n = 300;
      for (int i = 0; i < n; i++) {
        const double energy = cut * (1 + 1e-9) *
                              std::pow(30 * u::MeV / cut, static_cast<double>(i) / (n - 1));
        const double
            p = RMGInnerBremsstrahlungProcess::ComputeIBSpectrum(energy, cut, log_omegas, cdf, z, a);
        const double bound = RMGInnerBremsstrahlungProcess::EmissionProbabilityBound(energy, cut, z, a);
        if (!(p <= bound)) {
          std::cout << "bound " << bound << " below probability " << p << " at " << energy / u::keV
                    << " keV, cut " << cut / u::keV << " keV, Z = " << z << "\n";
          return 1;
        }
        if (bound > 0) worst = std::max(worst, p / bound);
        n_checked++;
      }
    }
  }

  std::cout << n_checked << " energies checked, largest probability / bound: " << worst << "\n";
  return 0;
}
