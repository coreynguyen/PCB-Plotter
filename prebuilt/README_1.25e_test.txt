PCB Plotter 1.25e - TEST BUILD (MinGW-w64 / GCC, x64)

Not the Visual Studio build. Built from branch testbuild-1.25e = main + PR #6 + PR #7.
Self-contained: no MinGW runtime DLLs needed. Run PCBPlotter.exe; pcbp_thumb.dll is the
Explorer thumbnail provider (optional; register it only if you want thumbnails).

Changes to test:
- Export layers are just sets of placements. Board side "Auto" (default): the side
  most of the layer's placements are on, bottom = Flipped. Top / Bottom / Flipped by
  hand turns Auto off for that layer.
- Export never refuses over side assignment; nothing is dropped from a program.
- New projects: "SMD Side 1" / "SMD Side 2", linked. Existing projects keep their names.
- Gerber: Add Outline bridges breakaway-tab gaps; Save Outline dialog; Align Plot list sorted.
- IPC-D-356: part rotation recovered; Checks > Auto-fix > Normalise off-axis packages.
- Polarity button cycles Off -> Markers -> Markers + all pin-1 pads.

Not run on Windows before release: check a program in the machine software before production.
