# Make it look good

The renderer gives you correct light. It does not choose a picture for you. These ten steps do, for a person or for an AI agent. Left alone, most first scenes look the same: a grey void, evenly spread boxes, one flat light and a lot of glow.

## Ten steps

1. **Write one sentence first.** Name the place, the time, the weather, the main material and the feeling. "A fishing harbour after rain, low sun, wet planks, calm."
2. **Pick one look and keep its numbers.** Start from the closest one below and change at most two values.
3. **Block it out in grey.** Place the ground, the subject, something near the camera and something far away. Add one thing of known size: a door is 2 m, a person 1.7 m. If the picture is dull in grey, no effect will save it.
4. **Three groups of brightness.** Near, middle and far must differ. Put the strongest contrast on the subject.
5. **One main light with a reason**, such as the sun, a window or a lamp. The shadow side gets about a quarter of the light, in the opposite temperature.
6. **Real materials.** No pure black and no pure white: paint and stone lie between 0.04 and 0.8. Vary the roughness inside one surface. Wet things are darker and smoother.
7. **Break the pattern.** Group things in threes to sevens and leave gaps. Mix three sizes. Turn, scale and sink each copy. Cover the line where a thing meets the ground with grass, stones or dirt.
8. **Then air, then finish.** Fog separates near from far. It does not hide a missing world. Keep `bloom` at 0.16 or less. If you can point at an effect, halve it.
9. **Look, name, fix.** Take a picture from the player's camera. Write down the three worst things as facts: "the crates float", "the ground repeats every 4 m", "wall and face are equally bright". Fix the first and take the same picture again.
10. **Keep the best picture.** Undo a change that does not win side by side.

Work in this order: shapes, materials, light, air, effects. Never repair a problem with a later step.

**Stop and rebuild** when you see a glowing box as the hero, one colour over the whole frame, empty flat ground up to the horizon, equal spacing, or things without a shadow where they touch the ground.

## Looks to start from

`npx raysynapse new` writes these into `src/look.ts`, each with its sun, sky, clouds, fog, exposure and colour. The same file is in `node_modules/raysynapse/template/src/`. For a game in C++ copy the numbers: the names are the same.

| Look | For | Take care |
| --- | --- | --- |
| `afternoon` | A friendly default. Clear shapes and long views | Turn the sun, so that the subject has a light and a dark side |
| `golden` | Warmth, endings, travel | The sun stands beside or behind the subject. Leave the shadows cool |
| `overcast` | Calm, sadness, realism | There are no sun shadows, so colour and contact with the ground carry the picture |
| `dusk` | Lamps against a sky with colour left | Lamp pools a little brighter than the sky |
| `night` | Lanterns, neon, fear | Few lamps, two colours. Keep silhouettes against the sky |
| `fog` | Forests, mystery, small worlds | Something dark near the camera gives depth |
| `snow` | Cold and clear | Snow is bright, about 0.8, with blue shadows |
| `noon` | Deserts, sport, heat | Short shadows. Colour comes from the ground |

Rooms have no sky to help. Let one window or one lamp be the main light, add two or three weak lamps where a room would have them, and leave the corners dark.

## Check it

```sh
npx raysynapse shot start hold:w:2 walked corner
```

It plays the page, takes the pictures and names what it can measure: things that float or sink, lost contrast, burnt whites and the size of everything. It cannot say whether the picture is good. Look at it, or let somebody look who has not seen the code and knows only the sentence of step one. In a C++ game [`./dev shot`](agents.md) does the same.
