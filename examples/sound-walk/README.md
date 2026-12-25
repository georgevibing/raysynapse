# Sound Walk

A small yard to listen to. Roll the starter's robot past a fire, into a hall that echoes and up to a sentry that changes the music, while a drone flies by. It uses everything in the sound module at once and runs on Windows and in the browser from the same [main.cpp](main.cpp).

[Play it in your browser](https://raysynapse.com/sound-walk/) and put headphones on. Press a key first, because browsers are silent until then. Or build it:

```sh
./dev sound-walk          # Windows
./dev sound-walk --web    # Chromium, Edge or another browser with WebGPU
```

| Key | What happens |
|---|---|
| **W** **S** | Roll forwards and back |
| **A** **D** | Turn |
| **Space** | Clap, and hear the place answer |
| **1** | A message. Music and effects step back while it speaks |
| **2** | Six hundred sparks in three seconds |
| **3** | Headphone sound: as the system says, on or off |
| **4** | The name and level of each sound at its place, and why others are silent |
| **`** | Fly freely with the ears at the camera, and back |

## What to listen for

| Go here | You hear | Guide |
|---|---|---|
| Around the fire on the left | It moves around your head and dulls with distance. Press 3 to compare | [Places](../../docs/sound-space.md) |
| Across grass, stone and wood | Another rolling sound for each ground, and joints that never click the same way twice | [Variation](../../docs/sound-feel.md) |
| Under the drone | Its pitch falls as it passes, and its rotors follow their speed | [Variation](../../docs/sound-feel.md#follow-a-value) |
| Outside the hall | The radio is dull behind the wall and comes out of the door | [Walls](../../docs/sound-rooms.md) |
| Inside the hall | A clap rings for two and a half seconds | [Echo](../../docs/sound-rooms.md) |
| Up to the red sentry on the right | Plucks join the music, then drums. Close to it the fight begins on the next bar | [Music](../../docs/music.md) |
| Anywhere, with key 2 | The nearest sparks. The music and the radio stay | [Many sounds](../../docs/sound-voices.md) |

## Where the sounds come from

[sounds.mjs](sounds.mjs) makes all of them from numbers during the build, except two. The fire and the music on the radio are the [CC0 recordings](../last-coal/audio/README.md) of The Last Coal. The radio plays for 52 seconds, so it is read while it plays.

## Check it

`./dev sound-walk --web` and `?smoke=900` play the same walk each time. `window.game.snapshot()` has `game.sound` with every sound that plays, its level and the reason why others are silent.
