(manual-fastfiber)=

# Deriving the fast fiber transport parameters

The `remage-fastfiber` command-line tool derives the `RMG_FASTFIB_ATTENUATION`
table and the effective velocity `RMG_FASTFIB_VELOCITY` for the fast transport
in wavelength-shifting fibers (see the section on the custom WLS process in the
physics list documentation) from a full optical simulation of a single fiber.

The fiber is taken from an existing GDML geometry, so that the materials, their
optical properties and the surfaces of the fiber are exactly the same as in the
simulation that is going to use the fast model.

## Usage

```console
$ remage-fastfiber l1000.gdml --fiber-lv fiber_coating_l1349_tpb1093 --threads 8 --validate 5
```

`--fiber-lv` is the name of the outermost logical volume of a single fiber (e.g.
its wavelength-shifting coating). The fiber core is found by descending the
chain of single daughter volumes, all of which have to be placed concentrically
and unrotated; it can also be selected with `--core-lv`. The fiber axis has to
be the local z axis.

The tool writes:

- `<output>.json` with the derived points, the fit result, the effective
  velocity and the resulting attenuation table,
- `<output>.pdf` with an overview plot,

and prints a snippet to attach the table to the core material with pyg4ometry.

## Procedure

1. **Geometry extraction:** The fiber volume is placed unrotated in a box of the
   material surrounding the fiber in the source geometry (or
   `--medium-material`). Border surfaces between one placement of the fiber and
   its mother volume in the source geometry are re-created. At both end faces,
   ideal photon detectors (efficiency 1, no reflection) are directly coupled, so
   that every photon reaching an end face is detected. The extracted geometry
   can be saved with `--write-gdml`.
2. **Simulation:** At several positions along the fiber (`--positions` uniform
   positions and `--end-distances` close to one end face), photons are emitted
   isotropically and uniformly in the cross-section of the core, with the
   `WLSCOMPONENT` emission spectrum of the core material. This corresponds to
   the photons after the last wavelength shift in the core, which are handled by
   the fast model.
3. **Analysis:** For each position and fiber end, the transport efficiency per
   hemisphere is the number of detected photons divided by half the number of
   emitted photons. Each position thus yields two points. Above
   `--fit-min-distance` (default: 5 times the core width), the points are fitted
   with two exponential components for the light transported in the cladding and
   the core:

   $$
   \varepsilon(d) = a\, e^{-d/\lambda_\text{short}} + b\, e^{-d/\lambda_\text{long}}
   $$

   Closer to the end face, also light that is not trapped reaches the end face
   directly; here, the measured points are used in the table. The effective
   velocity is obtained from a linear fit of the mean arrival time vs. distance.

4. **Validation (optional):** With `--validate N`, photons of `--wavelength` are
   emitted in the core at different positions and shifted by the regular WLS
   process. The detected fractions and arrival times are compared between the
   full simulation and the fast model using the derived table.

:::{note}

The tool simulates only the transport of the shifted photons along the fiber;
the ideal end-face detectors define the efficiency as "reaching the end face".
The coupling to the photon detectors (gaps, surfaces, detection efficiency) is
simulated normally in the fast model, as the photons are placed at the end face
of the fiber.

:::
