# Project panel thumbnails and icons

Asset-type icons use the full-color SVG set in [`../assets/`](../assets/)
(64×64 grid, one colored page per file type, white glyph). Unlike the line
icons in [`../ui/`](../ui/), these keep their authored colors and are only
used by the Project window. They are embedded into the editor at build time.

The Project panel displays the asset itself or a generated thumbnail when
available. This includes images, materials, supported 3D models, and audio
waveforms. Folders have a filled tile in the grid and an SVG glyph in the
folder tree.

`object_reference.png` is used by the editor's object-reference picker.
This directory is copied beside the editor under `resources/icons/project/`.
