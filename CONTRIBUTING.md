# Contributing

Pull requests are welcome against `main`. Keep changes small and focused, and make sure CI passes.

## Build and test

Clone with `git clone --recursive`. Build with `make` and run the host tests with `make -j4 test`. Options and toolchain: [`docs/build.md`](docs/build.md). Every pull request, a draft too, gets the full check, merged with `main`: all images, all host tests and the ESP32-S3 builds ([`docs/build.md`](docs/build.md#ci)).

## Rules

- **Never commit firmware, flash dumps, captures or keys.** A dump of a real bridge holds its network key. Enable the pre-commit hook once per clone with `git config core.hooksPath .githooks`, run `tools/check-no-firmware.sh --new` before you push, and never use `git add -f` or `--no-verify`. The `no-firmware` CI job checks every push.
- **Radio.** The bridge sends on its own network's channel and no other. A new network goes on channel 26 (868.3237 MHz), as tado's do. For tests within range of a live tado network build with `make RADIO_NET_CHANNEL=16` before the first pairing. Follow the radio rules where you live.
- **HomeKit.** Only an image built with `HOMEKIT=1` may drive the HomeKit coprocessor's I2C bus, and only to read it and have it sign a challenge, as stock does. Nothing else is written to it, and the chip stays as shipped. See [`docs/homekit.md`](docs/homekit.md).
- **SWD.** Never reconfigure PA13 or PA14.
- Changes to radio timing, the bootloader or the storage format need extra review: say so in the pull request.

## Branches

Name a branch by what it is for, then a few words: `feature/`, `fix/`, `docs/` (notes alone) or `chore/` (CI, tools, clean-up), such as `fix/boost-lost-after-restart`. Start a pull request's title with the type: `fix: keep a boost after a restart`. Branches named `upstream/` hold a fix for the [original project](https://github.com/aavdiere/tado-bridge-firmware) and start from its `main`.

## Docs

Notes live in `docs/`, one Markdown file per topic, listed in [`docs/README.md`](docs/README.md). Cite every claim about hardware, tado's protocol or another project with a path and line number, name our own code by file and function, and tag claims **[V]** measured on hardware, **[D]** documented, or **[I]** our inference. Record conflicts between sources instead of picking one silently.

## AI assistance

This project is heavily AI-assisted. `CLAUDE.md` and `.claude/agents/` describe how. Contributions made with or without AI are fine; you are responsible for what you submit.

## Licence

By contributing you agree that your contribution is licensed under the MIT licence of this project ([`LICENSE`](LICENSE)).

## Making a release (maintainers)

1. Note each notable change under `## [Unreleased]` in [`CHANGELOG.md`](CHANGELOG.md) as it lands, in the same pull request.
2. To release, rename that section to the version and date, for example `## [0.2.0] - 2027-01-15`, add a new empty `## [Unreleased]` above it and the compare link at the bottom. Do it on a `docs/` branch and merge its pull request, as `main` takes no direct commits.
3. Tag the merged commit on `main` and push the tag: `git switch main && git pull`, then `git tag -a v0.2.0 -m "v0.2.0" && git push origin v0.2.0`. Release tags cannot be moved or deleted afterwards; a fix becomes a new patch version.
4. CI builds the clean image from the tag and creates a draft GitHub release whose notes are that `CHANGELOG.md` section. It refuses a tag without a dated section.
5. Check the draft's binary (review and bench run), then publish the draft on GitHub.
