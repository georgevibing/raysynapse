# Documentation

What goes into the README, a guide and the engineering record. A change to what a game can do changes its guide, its example and its tests with it.

## README

The [README](../../README.md) is for someone who has never seen RaySynapse. It shows what the renderer looks like, says what you get and leads to a running game. It is not a log, a manual or a place for announcements.

**The outline is fixed.** After the title, the badges, the navigation and one picture come these sections: Why RaySynapse, Quick start, Features, Gallery, Documentation, Platforms, Project status, Contributing, Licence. Changing it is a [project decision](decisions.md#the-readme-is-the-front-page), made together with [tools/readme.test.mjs](../../tools/readme.test.mjs) and with its reason.

- New work goes into a guide and the [feature matrix](../features.md). The README changes only for what a newcomer needs: another platform, a changed first command, or a few linked words in one of its feature rows. Release notes, measurements, dates, test results, code of the API, lists of options and troubleshooting stay out.
- Write short sentences in plain words. Link each claim to the guide that proves it, keep it in line with the feature matrix, and state limits plainly under Platforms and Project status.
- When a section is full, move detail into a guide. The limits of the test stay.

Run `node --test tools/readme.test.mjs` after a change.

## Guides

A guide is for someone who makes a game. It says what you get, how to turn it on, what it costs and where it stops.

- **Add a page only for something a reader can use.** A feature that a game turns on gets one guide, one row in [features.mjs](../../tools/features.mjs) and one row in the [map](../map.mjs). A new option, tier or fallback goes into the guide of its feature, and an example has its own README. A task, an experiment, a plan, a review or a measurement is never a guide.
- **The map is the only navigation.** The address of a page never changes. A new group or section is a [project decision](decisions.md#guides-have-one-shape).
- **Every feature guide has the same five parts**: an opening of at most 60 words, `Turn it on` or `Use it`, `Cost`, `Limits` with what draws instead on the fallback, and `When it fails`. A separate task is a `###` heading inside one of them. `node tools/guides.mjs <id>` checks a guide.
- **Describe both paths on all three APIs.** Say what a technique and its fallback each need and cost, and what a player loses on the fallback. Link an example that runs.
- **Use everyday names.** The title is what a player or a developer calls the feature. Explain a term once or link the [glossary](../glossary.md).
- **The first example uses the reader's own data.** Keep simulation apart from drawing, and link the source of the example for a complete effect.
- **Edit before you add.** Take out history, internal names, repeated warnings and a second explanation of the same step. Split a guide that has grown too long by feature, never by date.
- A new or changed entry point also changes [Get started](../start.md).

Run `node --test tools/manual.test.mjs` after a change to a guide or the map. The API pages and the tables of settings are [generated](../../CONTRIBUTING.md#update-the-generated-files).

## Pictures

Show only frames from a running player. Say beside a picture when its scene adds passes of its own or uses an experimental path. Keep generated art apart from captures. Give every picture alt text, and in the README link it to a live page where there is one. Commit only media that somebody has looked at and that the project may publish.

## Engineering record

Measured numbers, dates, hardware, task IDs, failed approaches and review notes go into the [test log](../progress.md) or a page in `docs/engineering`. How a technique works inside goes into [How the features work](how-it-works.md). The guide gives the conclusion in one sentence and links the record. A new record gets a row under `Engineering record` in the map, which keeps it out of the sidebar.
