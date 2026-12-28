# Contributing to watch

Thanks for helping! watch is BinX's package that tells a program when files change, and gives the lines of a file as it grows.

## Reporting a problem or an idea

Questions and open-ended ideas go to the [discussions board](https://github.com/orgs/binx-lang/discussions), shared by every BinX repository. For a bug or a concrete change, use the issue forms: they ask for what's needed to act on it (your system and the kind of disk, what you did to the files, what was told and what you expected, `binx --version`). Search the issues first; it may already be there. A security problem goes to GitHub's private [Report a vulnerability](https://github.com/binx-packages/watch/security/advisories/new) form, never a public issue.

## Pull requests

Every change comes with a test, and `./test.sh` passes: it runs the tests and requires every line of the package to run, on Linux and on a Mac. Format with `binx fmt`, and say what changed in the README.

One rule comes before all others: **what the system says is only a hint of where to look**. What is told comes from the disk, compared with what is known. A new event of a system becomes a name to look at (`watching/hearing.bx`), and never a change by itself.

- **No test may depend on luck.** A test waits until something is told (`helping.until`), for as long as a slow machine needs; or it asks for a look (`helping.calm` and `after_look`), and then what is told is exact. What the system can't be made to say is pretended (`tests/engine_test.bx`). Run the tests ten times before you send a change.
- A change to `c/system.c` or `c/disk.c` is tried on both systems: each has its own half.
- No call in `c/` may wait for anything but a disk: it would hold up the whole program.
- A change that touches speed comes with the numbers of `bench/run.py` before and after.

For anything bigger than a fix, open an issue first. One pull request per change.

Everything else (how to behave, what makes a good change) is in the [BinX contributing guide](https://github.com/binx-lang/compiler/blob/main/CONTRIBUTING.md).

## License of contributions

This repository is licensed under the [Apache License, Version 2.0](LICENSE). By sending a pull request, you agree that your contribution is licensed the same way (section 5 of the license), including its patent grant. Only send code you wrote yourself, or code whose license allows it.
