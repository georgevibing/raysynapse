# Toy Town

Two hundred wooden people run errands in a small town. Get in their way: drop crates, lift the bridge, shut the garden gate or call everybody to you. They find another way around it. It runs on Windows and in the browser from the same [main.cpp](main.cpp).

[Play it in your browser](https://raysynapse.com/toy-town/). Or build it:

```sh
./dev toy-town          # Windows
./dev toy-town --web    # Chromium, Edge or another browser with WebGPU
```

| Key | What happens |
|---|---|
| **W** **A** **S** **D** | Walk |
| **Shift** | Run |
| **Mouse** | Look around |
| **1** | Put a crate in front of you |
| **2** | Clear all crates away |
| **3** | Call everybody to you |
| **E** | Lift the bridge, or let it down |
| **Q** | Shut the garden gate, or open it |
| **4** | Show the ground, the ways and what they cost |
| **`** | Fly freely, and back |

## What to try

| Do this | You see | Guide |
|---|---|---|
| Walk into a group | They step aside, and nobody walks through you | [People who move themselves](../../docs/navigation.md#move-the-bodies-yourself) |
| Put crates across a street | The crowd bends around them, and takes the next street when the last gap is shut | [Changes](../../docs/navigation.md#change-the-world) |
| Lift the bridge | It waits until it is empty. Then everybody hops over the stepping stones, two at a time, and a queue grows | [Links](../../docs/navigation.md#change-the-world) |
| Let it down again | Those at the end of the queue leave it and walk over the bridge | [Links](../../docs/navigation.md#change-the-world) |
| Wait at the raft | It comes when somebody wants to cross, and leaves when it is full or nobody else gets on. Step on and ride along | [Ships and lifts](../../docs/navigation.md#walk-on-a-ship-a-train-or-a-lift) |
| Stand below the terrace with the stalls | Whoever is done there and goes south jumps down through the gap in the rail. The map has found that place by itself. You can jump down there too | [Jumps](../../docs/navigation.md#jump-down-across-and-up) |
| Walk up to a bird | It flies to another roof, lamp or treetop, around the houses and past the other birds | [Fly and swim](../../docs/flying.md) |
| Shut the garden gate | They walk around to the way in at the back | [Doors](../../docs/navigation.md#change-the-world) |
| Watch the lawn | Most keep to the pavement, because grass costs more than twice as much | [Prices](../../docs/navigation.md#change-the-world) |
| Press 3 | Two hundred find a place around you and come to rest | [Groups](../../docs/navigation.md#send-a-group-or-follow-somebody) |

## How it is made

[main.cpp](main.cpp) is the game: the player, the errands and the keys. [town.hpp](town.hpp) builds the town and its people from simple shapes. No model, picture or recording is needed.

Three parts are worth copying. The raft is ground that moves: `moveRaft` decides when it goes, and the crowd does the waiting and the riding. The bridge is a door for people and a model that turns: it shuts first and lifts when the last one has left it. Errands ask for `map.random` from where somebody stands, so nobody is sent to a place without a way.

## Check it

`?smoke=1500` plays the same scene each time. `window.game.snapshot()` has `game.town` with how many walk, wait, hop, have arrived or stand without a way, how many have jumped down, how many birds are in the air, where the raft is, and the time of a step.
