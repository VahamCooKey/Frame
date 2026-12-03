# Contributing to Frame

Thanks for taking an interest in Frame. Open an issue before starting a large change so we can agree on the problem and scope.

## Changes

Keep the player quick to open and easy to use. Preserve existing keyboard controls and playlist behavior unless the issue calls for a change. Follow the neutral, dark interface used throughout the app. Keep platform-specific window behavior in the native platform layer.

1. Fork the repository and make a focused branch.
2. Build and run `scripts/check.ps1` on Windows, `scripts/check.sh` on Linux, or `bash scripts/build-macos.sh` on Apple Silicon macOS. See the [cross-platform compatibility notes](docs/CROSS-PLATFORM.md) for shared-code and packaging regression checks.
3. Describe what people can do differently after the change. Include screenshots for visible interface changes.
4. Open a pull request and link the issue it addresses.

Do not add sample media unless you have the right to redistribute it. Do not include personal media, access tokens, private URLs, logs containing private information, or build output.

## License

By submitting a contribution, you agree to license it under the project's GNU GPL version 3 only. You also grant VahamCooKey a perpetual, worldwide, royalty-free right to license your contribution under other terms, including the commercial license described in [COMMERCIAL-LICENSE.md](COMMERCIAL-LICENSE.md). You keep the copyright in your contribution. Keep third-party assets and their attribution with the files they cover. See [Licensing](docs/LICENSING.md).
