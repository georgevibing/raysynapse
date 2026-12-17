# RaySynapse contributor guidance

- Read [CONTRIBUTING.md](CONTRIBUTING.md) and the affected module guide. Keep the render core usable with GLM alone. Put application-specific logic in an example or host.
- With every feature or behavior change, update its public guide, example and tests in the same change. Explain how to try it, what to expect, limits and recovery. Update the [first steps](website/guides/start.md) and [documentation navigation](website/docs.mjs) when entry points change.
- Run `make check` for the portable suite and `make site` for the generated guides and flights. See [site development](website/README.md) for tools. Verify changed rendering paths on hardware, including motion. Identify custom shaders and experimental paths. Keep generated art separate from real player captures.
- Document new dependencies and assets in [NOTICES.md](NOTICES.md). Keep build output under `out/`. Commit only intended, reviewed web media. Never bundle private project content or credentials.
