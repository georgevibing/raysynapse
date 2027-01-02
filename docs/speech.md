# Speech

Play a line of dialogue and the mouth of the character follows it. The mouth shapes come from the sound itself, so it works with every recording, in any language, with no text and no extra files. On Windows and in the browser it is one line for each frame.

## Turn it on

You need [sound](sound.md) and a model whose [face](faces.md) has shapes for the mouth.

```cpp
auto line = sounds.play("greeting", {.group = groups::speech, .at = head}); // sounds/greeting.wav, .ogg or .mp3
// Every frame:
stage.face(hero)->mouth(sounds.mouth(line));
```

That is all. The mouth closes when the line ends, stops while the game is paused, speeds up with the pitch and stays in step when the browser or a wireless headset plays sound late.

In [TypeScript](typescript.md):

```ts
const line = sounds.play('greeting', { group: groups.speech });
renderer.start(() => hero.face.mouth(sounds.mouth(line)));
```

- **Play speech in `groups::speech`.** Such a file is listened to as soon as it plays, so the mouth is ready for the first word. For a sound in another group the first `mouth(voice)` starts that work, and the first moment of it may be missed. Load the line early and the start is always exact.
- **Say more with the face.** `face->set("happy", .4f)` and `face->look(player)` go on while the character speaks.
- **Louder or softer lips.** `face->speech(1.3f)` moves the mouth further, for a character who is seen from far away. `.7f` mumbles.

### Which mouths work

| The model has | What moves |
| --- | --- |
| The 15 shapes `viseme_sil` to `viseme_ou` | Each sound has its own shape. The best result |
| The 52 shape keys of ARKit | The same 15 shapes, made of lips and jaw |
| A `.vrm` avatar with `aa`, `ih`, `ou`, `ee` and `oh`, or only those of the 15 | Vowels |
| Only a joint for the jaw, or a shape key `mouthOpen` | The mouth opens and closes |

### Use the shapes yourself

`sounds.mouth(voice)` gives 15 numbers from 0 to 1 in the order of `animation::MOUTH_SHAPES`: silence, PP, FF, TH, DD, kk, CH, SS, nn, RR, aa, E, ih, oh and ou. They are for anything you like: a robot whose lamp glows with its voice, or a mouth that you draw as pictures.

## Cost

- **Processor.** A file is listened to once, beside the game and never on the audio thread. Then a call costs less than a microsecond.
- **Memory.** 750 bytes for each second of speech.
- **Download.** 40 kB in the browser, and nothing in a game that never calls `mouth`.
- **Every voice can move a mouth.** A crowd needs no setting.

## Limits

- **English is heard best.** Other languages work well too, but F and V often pass without the lip touching the teeth. Now and then the lips close where they should not.
- **It hears sound, not meaning.** It does not smile at a joke. Set the expression yourself.
- **Music and noise under the voice** make the mouth move for them too. Record speech dry and mix the music in the game.
- **Singing and whispering** give weaker shapes than speech.
- **There is no fallback to choose.** Windows and the browser use the same code and give the same shapes.

## When it fails

- **The mouth does not move.** Check `sounds.why("greeting")`: a sound that does not play has a shut mouth. Then check that the model has one of the mouths in the table.
- **The mouth moves too little.** Turn `face->speech()` up. An expression may hold the mouth: its `.speech` says how much is left.
- **The first word is missed.** The file was still loading. Call `sounds.load("greeting")` before the scene starts.
- **Nothing moves before the first click on a page.** Browsers play no sound until then. The line starts with the click, and so does the mouth.

How it works inside is in the [engineering record](engineering/how-it-works.md#speech).
