from __future__ import annotations

import numpy as np
from scipy.special import loggamma

ALPHA = 1 / 137.035999


def _fermi(z, w):
    """Fermi function of the Geant4 beta spectrum (G4BetaDecayCorrections), up to a constant factor."""
    g = np.sqrt(1 - (ALPHA * z) ** 2)
    v0 = 1.13 * ALPHA**2 * abs(z) ** (4 / 3)  # screening potential
    ws = w + v0 if z < 0 else np.maximum(w - v0, 1.00001)
    ps = np.sqrt(ws**2 - 1)
    eta = ALPHA * z * ws / ps
    return (
        np.exp(np.pi * eta + 2 * loggamma(g + 1j * eta).real)
        * ps ** (2 * g - 1)
        * ws
        / (w * np.sqrt(w**2 - 1))
    )


def ib_spectrum(w_prime, omega, z):
    """IB photons per unit photon energy emitted by a beta electron.

    Energies are total electron energy before the emission (`w_prime`) and
    photon energy (`omega`), in electron masses; `z` is the charge of the
    daughter nucleus, negative for beta+ decays. KUB formula (Hayen et al., Rev.
    Mod. Phys. 90, 015008 (2018)) times the Coulomb correction of Ivanov et al.,
    Phys. Rev. C 90, 064608 (2014), Eqs. 15 and 16.
    """
    w = np.maximum(w_prime - omega, 1 + 1e-12)
    p = np.sqrt(w**2 - 1)
    allowed = (w**2 + w_prime**2) * np.log(w + p) - 2 * p * w_prime
    phi = ALPHA / (np.pi * omega * np.sqrt(w_prime**2 - 1) * w_prime) * allowed

    # term of order (alpha Z)^2, angular integral in closed form as in remage
    b, x = p / w, omega / w
    c2 = b**2 + 2 * x + x**2
    c = np.sqrt(c2)

    def primitive(s):
        return (
            4
            * x**2
            * (1 + x)
            * (s / (2 * c2 * (c2 - s**2)) + np.arctanh(s / c) / (2 * c2 * c))
            - 2 * (2 * x + x**2) * np.arctanh(s / c) / c
            + s
        )

    angular = w**2 + (primitive(b + x) - primitive(np.abs(b - x))) / (2 * x * b**2)
    delta2 = (ALPHA * z) ** 2 * b * (1 + x) * angular / allowed

    phi = phi * _fermi(z, w) / _fermi(z, w_prime) * (1 + delta2)
    return np.where(w_prime - omega > 1, np.clip(phi, 0, None), 0)
