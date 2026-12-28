# Fork modified tdesktop submodules for Icon Pack seams

**WiredGram** maintains lightweight forks of `Telegram/lib_ui` (`batyka2001/lib_ui`), `Telegram/codegen` (`batyka2001/codegen`), and `Telegram/lib_lottie` (`batyka2001/lib_lottie`) referenced directly in `.gitmodules`, carrying minimal clean feature commits over upstream `desktop-app/*` for the **Icon Pack** runtime override seams (`IconMask` keys/transforms, live mask cache invalidation, and `Lottie::Icon` override resolution). Keeping these edits as clean submodule commits ensures `git clone --recursive` and standard CMake/CI builds work out of the box without custom patch-application wrappers and aligns with **WiredGram**'s standing rule against maintaining `.patch`-file series.

## Considered Options

- **Local `.patch` files applied by a build wrapper**: Rejected because it leaves dirty submodule worktrees, breaks standard `git clone --recursive && cmake` workflows, and reintroduces a patch-series workflow.
- **Vendoring full copies of `lib_ui`, `codegen`, and `lib_lottie` into the main repo**: Rejected because absorbing three fast-moving upstream libraries dramatically increases merge friction on upstream `tdesktop` rebases.

## Consequences

- Upstream `tdesktop` rebases require rebasing 1–2 small feature commits in each of the three forked submodules alongside the main repository.
