# Let players choose their controls

Let players put every action on the key, button or stick they like, with a warning when it is taken. Their choices and settings are saved as one short text. The menu, the prompts and the game follow at once. It is part of the input module, so there is nothing to add.

## Use it

Ask for a new control when the player picks a line of your menu, and bind what comes back:

```cpp
player.listen(Do::jump, Source::keyboard); // Or Source::pad.

// Once a frame, after player.update():
if (const auto chosen = player.heard()) {
    player.bind(*chosen);
    host::settings().set("controls", player.save());
}
```

While the player chooses, no action hears anything. Escape ends the wait, and so do eight seconds without a press. `player.listening()` gives the seconds that are left. [The recipe](recipes/choose-controls.md) has a whole menu in 40 lines.

Load the choices when the game starts:

```cpp
player.load(host::settings().get("controls", ""));
```

`host::settings()` is in every new game. It keeps [what the player chose](saving.md#keep-what-the-player-chose) on Windows and in a browser. With your own host, make a `save::Settings` of your own.

### Handle a key that is taken

`chosen->others` names the actions of the same set that use the control already. `bind(*chosen)` lets the two change places, so no action is left without a control. `bind(*chosen, true)` gives it to both. To cancel, call nothing.

### Change one of four directions

`listen(Do::move, Source::keyboard, 0, 2)` asks for the key that walks back. The third number picks one of the action's controls for this device, counted from 0. One more than there are adds another. The last one is the direction: 0 up, 1 left, 2 down, 3 right.

### Show them and put them back

`player.list()` has every action with its controls, and `player.text(control)` the words for each. `player.reset()` brings back all controls that the game made, and `reset(Do::jump)` those of one action.

### Make the game playable for more people

- Let players change **every** action, also pause and the camera.
- Offer a press in place of a hold: `player.toggle(Do::crouch, true)`.
- Put the [settings of the feel](input.md#set-the-feel) in the same menu. They are saved too.
- `player.without(Source::pad)` lists the actions that a gamepad cannot reach. Ask it in a test for each device that you promise.

## Cost

Nothing while nobody changes anything. A change takes a few microseconds. The saved text holds only what differs from your defaults, usually below 500 bytes.

## Limits

- **One control at a time.** Players cannot choose a chord such as Ctrl+S. Your own chords stay, and their last key can be changed.
- **Some keys cannot be chosen:** the Windows and Command key, Print Screen and the middle button of a gamepad. The system uses them.
- **Four new directions at once.** Ask for one after the other, or call `bind(action, bindings)` with a set of your own.
- **Fingers.** Buttons on a touchscreen belong to the page and are not chosen this way.

## When it fails

`load` never throws. It returns a line for each thing that it could not use, and that part stays as the game made it:

- **These are no saved controls, so nothing changed.** The text is empty or damaged. The controls in use stay.
- **"bind jump: Pad.leftStick" makes no sense here.** The action changed its type since, or the file was edited.
- **An action of another version of your game** is not used and not lost. The next `save` writes its line again.
- **`bind` returned false.** The action was changed after the player was asked. Ask again.
- **Nothing is there after a restart.** `host::settings().problems()` says why: the disk or the storage of the page is full or turned off.

[Compiled example](recipes/choose-controls.md) · [How this was measured](progress.md#choose-controls-and-record-input) · [How it works](engineering/how-it-works.md#input)
