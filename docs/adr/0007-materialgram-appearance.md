# Match Materialgram across the interface and built-in themes

WiredGram uses Materialgram 7.3.1.1 as the visual reference for shared controls, typography, automatic scaling, icons and chat layout, independently of the selected palette. Day and Tinted use Materialgram's embedded themes and accent behavior in Telegram's standard theme picker, with automatic night mode enabled by default.

## Considered options

The programmatic palette generator in ADR 0004 produced different colors and left Telegram's original geometry intact. We chose the reference palettes and shared control styles to preserve the same appearance across screens.

## Consequences

Existing default and generated themes migrate to the corresponding light or dark Materialgram theme. Explicit external themes, manual interface scale and user-selected icon packs retain precedence.
