# Curved mold Boolean regression

These small millimeter STL models are self-authored test geometry. They do not come from an external CAD model or
download. `generate.py` constructs every surface directly from polygon rings, triangle strips, and caps using Python's
standard library. It does not call ORNLSlicer, CGAL, OpenCASCADE, or a Boolean operation to construct the mold or the
expected result.

The mold is an 80 × 80 × 36 mm block with an open tapered elliptical pocket. The pocket has 32 angular sectors and a
constant Y-to-X radius ratio of 3/4. Its X radii are 10, 18, 22, and 24 mm at Z = 6, 14, 24, and 36 mm, respectively.
Straight ruled walls join those rings, giving the cavity a rounded bowl profile with changing draft. The blank is a
50 × 50 mm prism spanning Z = 3 through 24 mm. Subtracting the mold from the blank recovers the lower two pocket
segments. The blank's top cuts the inner wall along the Z = 24 mm ring, below the mold's top face.

| File | Vertices | Triangles | Solid volume (mm³) |
| --- | ---: | ---: | ---: |
| `mold.stl` | 194 | 384 | 202363.17964241817 |
| `blank.stl` | 8 | 12 | 52500 |
| `expected_cavity.stl` | 98 | 192 | 13166.255652224465 |

`expected_cavity.stl` is independently constructed from the three lower pocket rings and two disk caps. It is a positive
solid, with bounds (-22, -16.5, 6) through (22, 16.5, 24) mm. `expected.json` records these dimensions and measurements.
All three meshes are connected closed outward-facing genus-zero surfaces; the generator checks edge pairing, winding,
Euler characteristic, nondegenerate triangles, and signed triangle volume before writing files.

For N = 32 and aspect ratio q = 3/4, define K = q N sin(2π/N) / 2. A horizontal polygon section at radius r has area
K r². Each segment joining radii a and b over height h has volume K h (a² + ab + b²) / 3. Thus the expected cavity volume
is K [8(10² + 10·18 + 18²) + 10(18² + 18·22 + 22²)] / 3. These are the tessellated solid's values, rather than an
ideal smooth ellipse approximation.

Regenerate or verify the committed files from the repository root:

```sh
python3 tests/fixtures/boolean_mold/generate.py
python3 tests/fixtures/boolean_mold/generate.py --check
```

`boolean_fixture_tests` imports the actual STL files through the normal model loader, places them with a 90° Z rotation
and a (-30, 45, 7) mm translation, subtracts through `PartMetaModel`, and checks volume, world bounds, topology, and roles.
It saves an `.s2p` project, discards the model cache, reloads the embedded sources and generated result, and slices the
cavity into nine 2 mm layers. Every layer must have one contour matching an independently placed 32-sector polygon and
the area from the independent formula above. The full contour comparison uses symmetric difference area, so it checks
shape and XY placement while allowing collinear vertices introduced by triangulation and coordinate quantization.
Both the area and symmetric difference checks allow 0.15 mm²; volume allows 0.05 mm³ for float mesh coordinates.
Every layer must contain computed perimeter deposition paths, and the motion program must contain positive extrusion
XY perimeter moves with finite numeric values and positive feedrates. Neither source reference model may have toolpaths.

The saved sample uses an explicit Marlin profile: 2 mm layers, 3 mm bead/nozzle width, 1.75 mm filament, extrusion
multiplier 1, relative E extrusion, 6000 mm/min perimeter/travel speed, and 300 mm/min Z speed. The printer volume spans
X/Y = -100 through 100 mm and Z = 0 through 100 mm, containing the placed mold, blank, and generated result.

The test executable takes this fixture directory as its first argument. An optional second argument preserves
`curved-mold.s2p` and `curved-mold.gcode` in a review directory instead of temporary storage.
The project opens with the cavity visible and both original reference models hidden; use Show Model to inspect them.
