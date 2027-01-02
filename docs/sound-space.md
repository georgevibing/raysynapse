# Place sounds in the world

Give a sound a place and the player hears where it is and how far away. It follows moving things, gets quieter and duller with distance and changes pitch when it races past. With headphones it comes from in front, behind or above. It also plays on stereo, 5.1 and 7.1 speakers. New games do this from the start.

## Use it

Say where the sound is, and once a frame where the player listens from:

```cpp
sounds.play("bark", {.at = dog.position});

sounds.listen(camera, shot); // The camera of this frame and its shot number.
sounds.update(seconds);
```

`shot` is the number you also give to the renderer. When it changes, the camera has jumped, and sounds jump with it instead of gliding.

### Follow something that moves

Keep the voice and move it every frame:

```cpp
engine = sounds.play("engine", {.loop = true, .at = car.position, .space = {.reach = 150, .doppler = 1}});

sounds.move(engine, car.position);
```

### Listen in a game seen from behind

The camera hangs behind the character, so a sound at their feet would be metres away. Pass the character as the body. Distances count from there, and directions still come from the camera:

```cpp
sounds.listen(camera, shot, player.position);
```

### Say how far a sound carries

`Play::space` holds how a sound spreads. Distances are in metres and angles in radians.

| `Space` option | Meaning | Default |
|---|---|---|
| `close` | As loud as recorded up to here | 1 |
| `reach` | Silent from here on | 50 |
| `curve` | How it falls between the two: `curves::natural`, `linear`, `flat` or a function of yours | `natural` |
| `size` | Radius of the source. Within it the sound is all around | 0.5 |
| `doppler` | 1 changes the pitch of fast things as in nature | 0 |
| `air` | 1 dulls far sounds as outdoor air does | 1 |
| `cone` | Quieter and duller behind `Play::facing`, for voices and loudspeakers | Off |

A person who speaks towards `forward`:

```cpp
sounds.play("hello", {.at = head, .facing = forward, .space = {.cone = {.inner = .8f, .outer = 2}}});
```

### Let players choose headphones

Windows says when headphones are plugged in, and the mix follows by itself. Browsers never tell, so put a choice in your settings:

```cpp
sounds.headphones(sound::Headphones::on); // Or off, or automatic.
```

`state().headphones` says what plays now, and `state().channels` how many speakers there are.

## Cost

- **Processor.** 64 sounds that move take about 0.03 ms of every 21 ms on speakers and 0.15 ms with headphones. In the browser it is a third more. `listen` and `move` cost next to nothing.
- **Memory.** No more than a sound without a place.
- **Stereo files.** Each side has its own place, so they cost twice as much. Use mono for most sounds.

## Limits

- **Headphones.** Everyone hears through the measured head of a dummy. Most people hear left, right and distance well. Front and back are easier to tell apart when the camera turns.
- **Speakers.** With two of them, in front and behind sound the same.
- **7.1.** Windows only. A browser gets up to 5.1.
- **Height.** Heard with headphones. Speakers have no height.
- **Walls.** They muffle a sound when you [answer what stands between](sound-rooms.md#muffle-what-is-behind-walls).
- **Pitch.** `doppler` and `Play::pitch` together reach 16 times the recorded speed.
- **One listener.** A split screen shares it.

Surround speakers were tested as numbers in a buffer and not yet in a room.

## When it fails

- **`Sounds have a position, but no listener is set`.** Call `listen` every frame, before `update`.
- **Everything is too quiet in a game seen from behind.** Pass the character as the body.
- **A sound cannot be heard.** It may be further away than `reach`.
- **`Play::at or Play::facing is not finite`.** The sound was skipped. Look for a division by zero in the position.
- **The pitch jumps when something is teleported.** Moves faster than sound are ignored. For a shorter jump change `shot` or start the sound again.
- **Left and right are swapped.** Check that `forward` points into the picture and `up` points up.

[Compiled example](../examples/starter/template/main.cpp) · [How this was measured](progress.md#place-sounds-in-the-world) · [How it works](engineering/how-it-works.md#sounds-in-space)
