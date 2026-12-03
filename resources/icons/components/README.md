# Component icons

Full-color icons for components in the Hierarchy and Inspector: 16 px grid,
flat shapes, no outlines on solid parts. `currentColor` marks neutral parts
(camera body, speaker, lamp housing) and becomes light grey in the dark theme,
dark grey in the light theme. File names match `kIconNames` in
`src/editor/EditorIconSet.cpp`.

Every category uses one hue, so the color alone says what a component does:

| Category | Color | Icons |
|---|---|---|
| Transform | axis red `#F25F5C`, green `#7BCB4E`, blue `#4F9CF5` | transform |
| Rendering | blue `#4F9CF5` (light `#9CCBFF`, dark `#2F6FC4`) | mesh, skinned, terrain, subdivide, camera |
| Lighting | yellow `#F7C244` (light `#FFE08A`) | sun, bulb, spot |
| Audio | orange `#F28A3C` | audio |
| Physics | green `#5CC46B` (dark `#3E9A4D`) | rigidbody, collider_* |
| Animation | purple `#A47CF3` (light `#C9B1FF`) | animator |
| Scripting | teal `#2BBFA4` (dark `#1E8F7B`) | script |
| UI | pink `#EE6AA7` (light `#F7A8CC`) | canvas, text, image, button, button_group, spectrum |
| Optimization | slate `#8FA3BF` | cull |
| Post-processing | the four PS1 logo colors | postprocess |
| None / unknown | neutral | empty, model |

Physics, UI and culling shapes that describe a volume or area are outlines
with a faint fill of the same hue; objects you can see in the scene are solid.
