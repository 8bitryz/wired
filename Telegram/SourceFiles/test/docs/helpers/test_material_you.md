# Material You lifecycle

[Harness guide](../../README.md) · [Helper index](README.md)

This opt-in Debug scenario lives in [test_material_you.cpp](../../test_material_you.cpp).
Configure with `-DWIREDGRAM_TEST_MATERIAL_YOU=ON`, then build Telegram.
The scenario provider only runs when the environment variable
`WIREDGRAM_TEST_MATERIAL_YOU` is set and the app runs with `-testagent`.

Use an empty, disposable working directory with the harness marker. The
scenario changes settings, wallpapers and local theme files in that profile.
It needs no account. Never use a personal profile. On Linux run from the
checkout root with an available display or under Xvfb.

```sh
profile=$(mktemp -d)
touch "$profile/testing"
WIREDGRAM_TEST_MATERIAL_YOU=1 out/Debug/WiredGram -many -workdir "$profile" -testagent
cat "$profile/test_evidence/test_log.txt"
```

Check the final scenario verdict and completion marker. The checks exercise
the same controller as Appearance settings, palette notifications, the
default chat background, custom wallpaper, night switching, independent
chat and window palettes, preview cancellation and confirmed theme changes.
A bundled theme copied to a temporary file exercises local import. A cloud
identifier on a bundled theme exercises cloud precedence without a download.
The standalone lifecycle suite supplies simulated OS accent notifications.
Discard the disposable directory after reviewing the evidence.
