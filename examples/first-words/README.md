# First Words

A woman walks up a wet boardwalk at sunset, looks at you, smiles and says something. Then the camera is yours. It shows what turns a walking model into a person, and runs on Windows and in the browser from the same [main.cpp](main.cpp).

[Play it in your browser](https://raysynapse.com/first-words/) with the sound on. Press a key or click first, because browsers are silent until then. Or build it:

```sh
./dev first-words          # Windows
./dev first-words --web    # Chromium, Edge or another browser with WebGPU
```

| Input | What happens after the film |
|---|---|
| **Drag** or the right stick | Look around her. She keeps eye contact |
| **Wheel** | Closer or further away |
| **1** **2** **3** **4** | Smile, surprise, doubt, wink |
| **Space** | She says it again |
| **C** | From the start |
| **`** | Fly freely, and back |

## What to look at

Her body plays four ordinary clips: walk, stop, stand and talk. Everything else happens while the game runs.

| Look at | What does it | Guide |
|---|---|---|
| Her lips | They follow the recording. Nobody typed the words in or animated them | [Speech](../../docs/speech.md) |
| Her eyes | They find you a moment before her head turns, make small jumps and blink | [Faces](../../docs/faces.md) |
| Her brows and smile | One line of code each, at a time of the film. See `looks` in main.cpp | [Faces](../../docs/faces.md) |
| Her ponytail | It swings with her steps and the wind, and stays out of her neck and back | [Swinging parts](../../docs/swinging-parts.md) |
| Her feet | The clips walk on the spot. The program reads from the feet how far each step goes, so they do not slide | [Animation](../../raysynapse/animation/README.md) |
| Her skin, eyes and hair | Light goes a little way into the skin, the iris lies behind the cornea, and hair shines along the strands | [Skin](../../docs/skin.md), [eyes](../../docs/eyes.md), [hair](../../docs/hair.md) |
| The shots | Five shots with real lenses, then a camera that goes round her | [Cameras](../../docs/cameras.md) |

## Use your own voice

Put another recording over `voice/rainbow.mp3` and build again. A clean voice without music works best. Change the words and the times in `lines` at the top of main.cpp.

## Where the parts come from

[sources.json](sources.json) lists every file with its address and licence. The voice is speaker p257 of the [VCTK corpus](https://doi.org/10.7488/ds/2645) of the University of Edinburgh, [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/). The woman is invented. Her body starts from [MakeHuman](https://github.com/makehumancommunity/makehuman), CC0, and her movements are takes of the Open Motion Project by ACCAD, The Ohio State University, [CC BY 3.0](https://creativecommons.org/licenses/by/3.0/). The sky is the one of [Salt Flats](../worlds/README.md), and the wind is from [The Last Coal](../last-coal/audio/README.md). [shore.hpp](shore.hpp) makes the boardwalk, the lanterns and the water from numbers.
