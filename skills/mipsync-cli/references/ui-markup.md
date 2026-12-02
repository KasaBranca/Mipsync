# UI markup (.mui)

Write game UI as one `.mui` file per Canvas instead of creating UI entities one
by one. The Editor turns the file into ordinary UI entities that the PC player
and the PS1 build both use.

## Workflow

1. `mipsync ui reference --json` lists every element, attribute, default and
   an example. It is generated from the validator, so trust it over memory.
2. Write `ui/<Name>.mui` in the project.
3. `mipsync ui validate ui/<Name>.mui --json` reports every problem with line,
   column and suggestions. Fix all of them before applying.
4. `mipsync ui apply ui/<Name>.mui --json` generates the entities (Undoable).
   It also checks that each `onClick` target exists in the scene.
5. Check the result with `runtime capture --file ui-check.png` (the Game View
   must be visible) or during Play, then `scene save`.

After the first `ui.apply`, the Editor regenerates the UI whenever the file
changes. Edit the `.mui`, never the generated entities: they are replaced.
Entity IDs stay the same for elements whose position in the file is unchanged.

## Shape of a file

```xml
<Canvas reference="320x240">
  <Column anchor="top-left" x="8" y="8" gap="4">
    <Text id="score" size="16">SCORE 0</Text>
  </Column>
  <Panel id="pause" visible="false">
    <Image color="#000000a0" />
    <ButtonGroup anchor="center" width="120" align="stretch" gap="4">
      <Button onClick="GameFlow.Resume">Resume</Button>
      <Button onClick="GameFlow.Quit">Quit</Button>
    </ButtonGroup>
  </Panel>
</Canvas>
```

- `Column`, `Row` and `ButtonGroup` stack their children with `gap`,
  `padding`, `align` and `justify`, and size themselves to fit.
- Inside `Canvas`, `Panel` and `Image`, children attach with `anchor` plus `x`
  (right) and `y` (down). A `Panel` or `Image` without a size fills its parent.
- Sizes are reference pixels. Text width is estimated; give `width` when a box
  must be exact.
- `Button` must be inside `ButtonGroup`; its content is the label.

## Connecting scripts

- `onClick="Class.Method"` calls `public void Method()` (no parameters) on the
  scene entity that has that script. Add the script before `ui.apply`.
- Give elements an `id` and change them from Mips#:
  `UI.SetText(Scene.Find("score"), "SCORE " + score)`, `UI.SetTextVisible`,
  `UI.SetImageVisible`, `UI.SetColor`, or `Scene.Find("pause").SetActive(true)`.
- `{Script.field}` bindings are not supported yet; set text from the script.
