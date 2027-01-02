# Contributing

firefly-touch is a personal project maintained by one person. Issues and pull requests are
welcome; there is no guaranteed response time.

## Before you change code

- Open an issue first, labelled `enhancement` or `bug`, scoped to one reviewable piece of work.
- Branch as `feature/<issue#>-<slug>` and open a pull request against `main`.
- Documentation-only changes do not need an issue.

## Before you open a pull request

- Run the host tests for anything you touched (see `components/*/host_test` and
  `main/host_test`). CI runs them all with `-Werror`.
- Build the affected project (README.md covers the toolchain). For the Android app, run
  `./gradlew testDebugUnitTest` in `android/`.
- Say in the pull request what was tried on real hardware and what was only simulated.
- Only contribute code that can be released under the [MIT License](LICENSE).

## Secrets

Never commit keys, passwords, device MAC addresses, an `sdkconfig` or a `*.local.*` file.
They belong in `secrets.local.defaults`. CI checks for this.

## Security problems

Please follow [SECURITY.md](SECURITY.md) instead of describing them in a public issue.
