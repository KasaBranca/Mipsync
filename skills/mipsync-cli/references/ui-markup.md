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
4. With the project open in the Editor, run
   `mipsync ui preview ui/<Name>.mui --image ui-check.png --json`.
   This draws the Canvas independently of the current Editor view.
5. Run `mipsync ui apply ui/<Name>.mui --json` to generate the entities. It
   checks the button handlers and bound fields against the scene.
6. Test the UI in Play Mode and save the edit scene with `scene save`.

After the first `ui.apply`, the Editor regenerates the UI whenever the file
changes. Edit the `.mui`, never the generated entities: they are replaced.
Entity IDs stay the same for elements whose position in the file is unchanged.

## Shape of a file

```xml
<Canvas reference="320x240">
  <Column anchor="top-left" x="8" y="8" gap="4">
    <Text id="score" size="16">SCORE {GameFlow.score}</Text>
  </Column>
  <Panel id="pause" visible="{GameFlow.paused}">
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
- A `Text` can include one `{Class.field}` binding with optional text around
  it. Public `int`, `float`, `double` and `bool` fields are accepted. Text
  displays integers by truncating toward zero and shows booleans as 0 or 1.
- Use `visible="{Class.field}"` to show a subtree when the field is nonzero,
  or `visible="{!Class.field}"` to show it when the field is zero.
- Apply generates a Mips# controller under `assets/scripts/ui/` when the
  document has bindings. Keep the generated controller with the saved scene
  so desktop and PS1 builds can use it.
- To preview a specific state, pass
  `--values '{"GameFlow.paused":true,"GameFlow.score":120}'`. The preview uses
  the scene's configured field values where no override is supplied.
- For direct Mips# control, give an element an `id` and use calls such as
  `UI.SetText(Scene.Find("score"), "READY")` or
  `Scene.Find("pause").SetActive(true)`.
