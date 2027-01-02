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

Check the final scenario verdict and completion marker. The scenario verifies
the initial Day or Tinted theme, system mode and accent defaults, card order,
accent choices, both window colors, retention of Classic after switching modes
and cancelling a preview. It confirms local
and cloud themes using a temporary file and a synthetic cloud identifier.
Discard the disposable directory after reviewing the evidence.
