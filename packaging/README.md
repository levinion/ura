# Packaging

Arch Linux packaging for Ura, plus the GitHub Actions workflows that build
releases and publish to the AUR.

## AUR packages

| Package | Source | Maintained by |
| --- | --- | --- |
| `ura` | Tagged source tarball | `release.yml` on every `v*` tag |
| `ura-bin` | Prebuilt `linux-x86_64` release tarball | `release.yml` on every `v*` tag |
| `ura-git` | Git checkout of `main` | `aur-git.yml` when `packaging/aur/ura-git/` changes |

```sh
yay -S ura        # build from source
yay -S ura-bin    # prebuilt binary
yay -S ura-git    # latest main
```

`ura-bin` and `ura-git` provide and conflict with `ura`.

## Workflows

| Workflow | Triggers | Does |
| --- | --- | --- |
| `ci.yml` | Pushes and PRs to `main`, manual dispatch | Arch container build and `ctest` |
| `release.yml` | `v*` tags, manual dispatch with a `tag` input | Test, build a `linux-x86_64` tarball with checksum, publish a GitHub Release, then push the updated `ura` and `ura-bin` PKGBUILDs to AUR |
| `aur-git.yml` | Changes under `packaging/aur/ura-git/` on `main`, manual dispatch | Push the `ura-git` PKGBUILD to AUR |

CI never runs on `dev`; only `main` content is released.

## AUR publishing setup

The release workflows push to AUR over SSH and expect two repository secrets:

| Secret | Purpose |
| --- | --- |
| `AUR_SSH_PRIVATE_KEY` | Private key authorized for the AUR account that owns `ura`, `ura-bin`, and `ura-git` |
| `AUR_EMAIL` | Commit author email (optional, defaults to the maintainer address) |

One-time setup:

1. Create the AUR accounts at <https://aur.archlinux.org/packages/ura>,
   <https://aur.archlinux.org/packages/ura-bin>, and
   <https://aur.archlinux.org/packages/ura-git> (or take ownership with a
   first push).
2. Generate a dedicated key: `ssh-keygen -t ed25519 -f ~/.ssh/aur_ura`.
3. Add the public key to the AUR account, then set `AUR_SSH_PRIVATE_KEY` in
   the repository secrets to the private key contents.
4. Optionally set `AUR_EMAIL`.

`makepkg --printsrcinfo` runs as an unprivileged `builder` user because
makepkg refuses to run as root. Nothing is committed when the PKGBUILD and
`.SRCINFO` are unchanged.

## Manual testing

```sh
cd packaging/aur/ura
makepkg -si        # build and install from source
cd ../ura-bin
makepkg -si        # install the prebuilt binary (needs a published release)
cd ../ura-git
makepkg -si        # build and install the git package
```

Builds use CMake with Ninja in Release mode and install with
`DESTDIR="$pkgdir"`. Tests are included in CI and release builds
(`URA_BUILD_TESTS=ON`) but not in the packaged build (`OFF`). `ura-bin`
does not build anything: it downloads the release tarball and extracts it
into the package directory.
