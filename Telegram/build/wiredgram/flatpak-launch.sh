#!/bin/sh
if [ -n "$DISPLAY" ] && [ -n "$XCURSOR_THEME" ] && [ "$XCURSOR_THEME" != default ]; then
  if icons=$(mktemp -d) && mkdir "$icons/default"; then
    printf '[Icon Theme]\nInherits=%s\n' "$XCURSOR_THEME" > "$icons/default/index.theme"
    export XCURSOR_PATH="$icons:$XCURSOR_PATH"
  fi
fi
exec /app/libexec/WiredGram "$@"
