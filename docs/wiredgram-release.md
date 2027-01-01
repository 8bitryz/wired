# WiredGram builds and releases

The [WiredGram workflow](https://github.com/8bitryz/wired/actions/workflows/wiredgram.yml)
runs on pushes to main, pull requests and manual dispatch. The main repository
tracks the codegen, lib_ui and lib_lottie forks on matching deps/<name> branches. Keep
these branches reachable when updating the submodule pins.

## Publishing

Set TDESKTOP_API_ID and TDESKTOP_API_HASH in the repository's Actions secrets
using the application's [Telegram API credentials](api_credentials.md).
The compiled application includes these values. The workflow rejects the
Telegram test ID for distribution.

Push to main or select Run workflow on main. The checks job selects Release
only when both credentials are valid in format. Pull requests and builds
without release credentials use Debug with the Telegram test API. The Linux
Debug job runs a disposable Material You scenario.

A release needs passing native checks and both platform builds. The final job
publishes the portable Windows x64 ZIP, the Linux x86_64 tarball, a Flatpak
bundle and SHA256SUMS at the exact workflow commit. The build number is the
GitHub Actions run number. Verify downloaded files with
`sha256sum --check SHA256SUMS` from the directory containing all three files.
Install the bundle with `flatpak install --user WiredGram-x86_64.flatpak`.
