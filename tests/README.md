# Curve flattening unit tests

Headless C unit tests for the accuracy with which NanoVG flattens Bezier
strokes (the quadratic curves of glyph outlines, raised to cubics by
`nvgQuadTo`, then subdivided by `nvg__tesselateBezier`) into straight edges.

## Run

```sh
make test      # builds and runs; exit code 0 = all pass
```

No GPU or GL backend is needed: `tess_test.c` includes `nanovg.c` directly and
drives the internal tessellation through `nvgCreateInternal` with stub renderer
callbacks, then reads the flattened polygon out of the internal path cache.

## What is asserted

All geometry is checked against analytic ground-truth curve evaluation, never
against a reference polygon, so any subdivision scheme that meets the error
budget passes:

- **Contour accuracy** — the one-sided Hausdorff distance from the densely
  sampled true curve to the output polyline stays under a fixed screen-pixel
  bound (`SCREEN_ERROR_LIMIT_PX`).
- **Structure** — endpoints coincide with the curve ends, every polyline
  vertex lies on the analytic curve, and adjacent vertices are distinct.
  Either winding/orientation is accepted (the flatten step may reverse paths).
- **Density invariance** — the same screen-pixel error limit applies at device
  pixel ratios 1.0, 1.5, 2.0 and 3.0; higher density yields at least as many
  segments. A white-box test also pins the contract `tessTol = 0.25 / ratio`.
- **Curve shapes** — a short sharply turning stroke, a long shallow stroke, a
  diagonal hairpin, a wide glyph-bowl arc, plus cubic and near-flat cases.

The number and exact placement of segments are deliberately never asserted.
