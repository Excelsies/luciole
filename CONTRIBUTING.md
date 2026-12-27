# Contributing

luciole shares its conventions with [noctalia](https://github.com/noctalia-dev/noctalia) and umbriel: same team, same style. If in doubt, match what noctalia does.

## Documentation

[docs/user/](docs/user/index.md) contains guides for using Luciole. Update relevant user guides with behavior, configuration and shortcut changes in the same increment, and keep index links accurate. Module ownership is in [Module layering](#module-layering).

[PACKAGING.md](PACKAGING.md) remains the dependency/install guide and must change with packaging requirements. Documentation is ordinary Markdown checked by `just lint-prose`. `tools/sync-docs.sh` publishes docs/user/ to [docs.noctalia.dev/luciole](https://docs.noctalia.dev/luciole/) through a sibling checkout of noctalia-docs; no documentation formatter is needed.

## Code Style

Run `just format` before committing and `just format-check` to check. Code formatting requires [clang-format](https://clang.llvm.org/docs/ClangFormat.html) 23 or newer and uses the same `.clang-format` as noctalia; the recipes print the version in use. Keep editor formatting on the same version as your command-line formatter.

`just configure` creates a root `compile_commands.json` symlink to the selected Meson build directory, so clangd and clang-tidy see the build you are working in.

The repo includes `lefthook.yml`. Run `lefthook install` to install the pre-commit hook; it runs `just format-code` when C++ files are staged and refreshes the git index for tracked formatting changes.

Owned text files must not contain em dashes or trailing whitespace and must end with a newline; `just lint-prose` checks this.

### Lint

Code must pass clang-tidy with warnings treated as errors, using the same `.clang-tidy` check set as noctalia. `src/.clang-tidy` adds one project rule on top: functions in `src/` stay under 250 lines (`readability-function-size`); split a feature out instead of growing an orchestrator. `just lint` checks all of `src/`; `lib/` is linted in noctalia-shell. While iterating, lint only the `.cpp` files you touched; a plain multi-file `clang-tidy` call drops `src/`-only checks:

```sh
just lint <touched .cpp files...>
```

Headers are linted through the `.cpp` files that include them. Fix every finding before opening a pull request. Prefer the modern idioms the checks enforce: `auto`, ranges, `std::format`/`std::print`, `make_unique`, scoped locks, no C-style casts, uppercase literal suffixes (`1.0F`).

### Naming Conventions

|                        | Convention           | Example             |
| ---------------------- | -------------------- | ------------------- |
| Files                  | snake_case           | `directory_model.h` |
| Directories            | snake_case           | `browser/`          |
| Types / Classes        | PascalCase           | `DirectoryModel`    |
| Functions / Methods    | camelCase            | `selectAll()`       |
| Variables / Parameters | camelCase            | `scrollAnchor`      |
| Private members        | m_camelCase          | `m_selection`       |
| Enumerators            | PascalCase           | `SortField::Name`   |
| Macros                 | SCREAMING_SNAKE_CASE | `TEST_CHECK`        |

Scoped enums (`enum class`) use an explicit `std::uint8_t` underlying type where it makes sense.

Getters are the noun, without a `get` prefix: `snapshot()`, `selection()`.

clang-format inserts braces around every control statement body and clang-tidy enforces the naming table for enumerators and private members.

UI text matches noctalia-shell: menu items, actions, buttons, dialog titles, settings labels and choices, section and card titles, and field labels use Title Case, keeping articles, short conjunctions and short prepositions lowercase unless first or last (`Move Tab to New Window`, `Open With…`). Tooltips, placeholders, status lines, hints and messages stay in sentence case.

### Source Conventions

- `src/` and `lib/` are the include roots; project includes are relative to them (`#include "app/application.h"`, `#include "ui/style.h"`).
- Headers use `#pragma once` and sit beside their sources; there is no separate `include/` tree.
- Brace the body of every `if`, `else`, `for`, and `while`, including single statements.
- Use `[[nodiscard]]` only where ignoring the result is likely a bug: a call with side effects that reports failure or hands back something the caller must own, consume or keep (a handle, token or id), and `&&` builders. Mark result and status types with `struct [[nodiscard]] Name` instead of each function that returns them. Getters and pure functions go without it.

### Comments

Comments explain what the current code does and any non-obvious constraint a reader needs. Do not narrate history, rejected alternatives, or "why we don't do X"; git holds that. If a comment is longer than the code it describes, cut it down.

A subtle constraint (an ordering, a lifetime check, a workaround, a bug that must not come back) is a short comment at the code that enforces it, naming the test that pins it. There is no design-notes directory.

### Translations

User-visible text lives in `assets/translations/en.json` and is looked up with `i18n::tr` from `lib/i18n`. Luciole picks the language from `LC_ALL`, `LC_MESSAGES` or `LANG` once at startup and never switches it, so worker threads may call `i18n::tr` freely.

- Translate everything that reaches the screen: titles, menus, buttons, labels, tooltips, placeholders, status text, job reports and error sentences shown in the UI.
- Keep English: the product name, logs, anything printed to stdout or stderr, `src/app/cli.cpp`, lowercase internal error causes and config diagnostics, file-format and protocol tokens, size unit symbols and modifier names.
- Keys name what a string is for, not what it says, so the English can change without touching the key: `<feature>.<component>.<role>` (`settings.compact-menus.hint`, `actions.folder.needs-open`), lowercase with dashes, exactly three segments. Features are user-facing areas (`settings`, `transfer`, `permissions`), never source file names. Shared verbs and file attribute names (`Cancel`, `Open`, `Name`, `Size`) use `common.<role>`. Change a key only when the string's meaning changes, so translators retranslate it. Write every key as one complete string literal; never build keys at runtime.
- A sentence is one key with named placeholders: `i18n::tr("about.link.open-failed", "error", error)` with `"Could not open the link: {error}"`. Never translate fragments separately. Count-dependent text uses `i18n::trp` with a `key` and `key-plural` entry.
- Tables of `std::string_view` text hold keys in a field named with a `Key` suffix (`labelKey`), and the code that displays them calls `i18n::tr`. Never keep translated text in static storage.
- Keep en.json sorted with two-space indentation. `just i18n-check` rejects missing and unused keys; `just i18n-raw` lists English literals not yet behind `i18n::tr`. `tools/i18n-push.sh` and `tools/i18n-pull.sh` sync catalogs with Noctalia Translate; this fork does not run them, because they overwrite every locale file and would drop its own keys.
- The fork's own keys follow the same `<feature>.<component>.<role>` rule (`workbench.tooltip.share`, `folder-size.reason.unreadable`). A fork key may share its feature with upstream (`preview`, `settings`) but never its second-level component: the name `<feature>.<component>` must not exist upstream, as an object or as an entry, so upstream's keys are never edited or removed. Where upstream already has a key with the same text and the same meaning at the place of use, use that key instead of adding one. Fork keys are listed in `tools/i18n-fork-keys.json`, which has the catalog's layout. `assets/translations/en.json` is upstream's catalog plus those keys and is never merged by hand: after an upstream merge, run `python tools/i18n-rebuild.py` (it reads `upstream/main` with `git show`; `--upstream REF` names another ref). `--check` without `--upstream` reads the merge base of `HEAD` and `upstream/main`, the upstream point the catalog was built against, so a later upstream commit does not fail it. `python tools/i18n-rebuild.py --check` fails when the catalog is not what a rebuild writes, and every rebuild checks that the catalog cut down to upstream's keys equals upstream's file byte for byte. Its tests run with `python -m unittest discover -s tools/tests`. A fork sentence that depends on a plain integer count uses `i18n::trp` like upstream's; it keeps two complete keys, one for one and one for many, only where the count is shown grouped or preformatted (`workbench::countText`), because `trp` writes the count plainly.
- Text that a worker process (`--*-worker`, which runs before the catalog is loaded) produces for the screen goes over the pipe as keys or numbers, and the parent translates it; a worker never calls `i18n::tr`.

### Module layering

Each directory under `src/` builds as one static library in `meson.build` (`ui/browser`, `ui/controls`, `ui/dialogs`, and `ui/workbench` together form `ui`), and its dependencies list only the modules it may include. A module includes only these:

- `model`: plain option and enum types; nothing from `src/` or `lib/`. Text it names is a catalog key in a table field (`labelKey`), looked up by the code that shows it.
- `workbench`: the measured tree and the Workbench layout math (weights, shares, colors, geometry), and the sentences its scenes and tooltips show; `model`, `lib/i18n` and the standard library only.
- `formats`: file format readers, parsers and printers for previews; `model` and the standard library only. It holds no sentence the user reads: a reader's diagnostics are internal causes, and what a preview says about a file is chosen by the caller.
- `editing`: the editor's text, table and save-question models, and the rows of a view of changes; `formats`, `lib/i18n` and the standard library only.
- `fs`: GIO file access, locations, atomic writes, transfer result types; `lib/i18n` for user-visible text; no other module.
- `event_loop`: poll sources for the main loop; `lib/core`.
- `incant`: the client of the `incant-engine` program; GLib, `lib/core`.
- `git`: questions about a repository, put to the `git` program on a worker; `fs` for cancellation, GLib. It is the only place that runs `git`, and it runs it so that a repository's configuration starts nothing.
- `config`: settings and state; `model`, `fs`, `lib/i18n`.
- `browser`: directory models and controllers without view code; `model`, `fs`, `config`, `workbench`, `lib/core`, `lib/i18n`. Never `lib/render`, `lib/ui`, `lib/wayland`, or `src/ui`.
- `operations`: file jobs; `fs`, `model`, `lib/i18n`.
- `imaging`: image decoders, the shared `image_limits.h` and styled-text tiles; `fs`, `formats`, `model`, `lib`.
- `system`: icon themes and desktop entries; `lib`.
- `thumbnails`: thumbnail cache, workers, previews, and the file icon cache; `imaging`, `system`, `fs`, `model`, `formats`, `lib`.
- `clipboard` (Wayland clipboard and drag and drop payloads) and `platform` (launchers, desktop integration): `fs`, `lib`.
- `media`: video and audio playback; `lib/i18n`, the standard library, GStreamer and the Bink 2 decoder in `subprojects/libbink2` only. That folder is a pinned third-party copy: it is not formatted, linted or edited like our code, and every change to it is listed in its README and noted at the top of the file changed. Its public header `media/media_player.h` names no GStreamer type. The `media` build option picks the sources: the GStreamer player when GStreamer is found, otherwise a player that reports playback is not available, so callers build the same either way.
- `ui`: views and controls; any module above. `ui/controls` may include `browser/`, never the reverse.
- `app`: everything. Its internal `app-jobs` static library contains OperationHub and the activity snapshot adapter, depending only on `browser` and `operations`, so lifecycle tests can link it without window orchestration. Its internal `app-workbench` static library contains the Workbench session a page mounts, depending only on `ui` and `browser`, so its tests can link it without a window. Its internal `app-close` static library contains CloseGate, which asks pages with unsaved changes before a close, depending on nothing, so its test links without a window.

All modules share the `src/` include root, so Meson cannot reject an include of a forbidden `src/` module; review catches those. `model` and `formats` do not depend on `noctalia_ui_dep`, so any `lib/` include there fails to compile. `workbench`, `editing`, `media`, `fs`, `config`, `browser`, and `operations` link it only for `i18n/i18n.h`; review rejects any other `lib/` include there.

GIO file types stay behind `fs/`: public headers outside `fs/`, `thumbnails/`, and `imaging/` never mention `GFile`, `GFileInfo`, `GFileType`, or `GCancellable`. `browser`, `config`, `ui`, and `app` use the typed `fs/` API (`Location`, `FileType`, `CancelToken`, `runJob`, `fs/file_query.h`). Modules that drive GIO themselves (`operations`, `thumbnails`, `imaging`, `platform`, `clipboard`) reach it through `fs/gio_interop.h` in their `.cpp` files.

Inside `app`, `WorkspaceApplication` owns windows, tabs, and the `OperationHub`, which runs every file job independently of tabs and hands a job to another tab when its tab closes. Each tab is a `BrowserPage` (`app/page/`) that only orchestrates feature controllers; a new feature gets its own controller behind the `PageContext` interface (see the comment in `app/page/page_context.h`). Actions are declared once in `browser/action_registry.cpp`, with their handler row in `BrowserPage::runAction`.

### Palette colors

Fills, tints, and borders use a palette role: `SurfaceContainerLow` to `SurfaceContainerHighest` for raised backgrounds, the `*Container` roles for tinted fills, and `OutlineVariant` for borders. Do not blend a role with a hardcoded alpha (`colorSpecFromRole(ColorRole::Primary, 0.16F)`) to get a color the palette does not have; if no role fits, propose a new one in noctalia-shell. Alpha is for real transparency only: shadows, scrims, overlays, and fading content that is disabled, cut, hidden, or being dragged (`Node::setOpacity`), ideally through a named constant. `just role-alpha-check` (run in CI) rejects any role-plus-literal-alpha in `src/`; `lib/` is checked by the same rule in noctalia-shell.

### Code shared with noctalia-shell

`lib/` (UI controls, render, Wayland surfaces, core helpers) is copied from [noctalia-shell](https://github.com/noctalia-dev/noctalia); do not edit it here. Make generic fixes there first and resync the copy, so the two trees do not drift apart.

## Testing

Write test checks with `TEST_CHECK` and `TEST_NEAR` from `tests/test_check.h`, never `assert` or a per-file helper. `assert` compiles away under `NDEBUG`, so a release build would pass a broken test silently; `TEST_CHECK` prints the failed expression with its file and line and exits non-zero. The header refuses to compile with `NDEBUG`, so test executables set `override_options: ['b_ndebug=false']` in `tests/meson.build`. Wrap an expression that contains a top-level comma in an extra pair of parentheses: `TEST_CHECK((ids == std::vector<int>{1, 2}))`.

Tests are listed in the table in `tests/meson.build`: each links the module libraries it exercises and never lists `src/` files.

A test depends on nothing the CI image lacks. Assets come from the source tree: every test sets the asset roots from `-DLUCIOLE_SOURCE_ROOT` and loads the English catalog, so no installed copy is needed and tests assert English text; the test table also gives every test `LUCIOLE_LIBRARY_ASSETS_DIR` for the font fixtures. Fonts are the bundled icon font or the image's Noto and Adwaita fonts; a test of a fallback face skips, with its reason printed, on a machine whose fonts have no glyph for it. CI runs as root, which ignores permission bits, so a check that a mode refuses access runs only when `geteuid()` is not 0, and prints a skip line otherwise. Renderer output is checked by what it shows, with margins a GPU and Mesa's software renderer both meet.

Processor time is not a unit check. A test that bounds the time of an operation with an absolute number uses `test::withinBudget` from `tests/cpu_budget.h` and sets `'cpu_budget': true` in the test table: the unit run prints the time and the bound and enforces nothing, and `meson test --benchmark` runs the same executable with `LUCIOLE_CPU_BUDGET` set, which enforces the bound. A bound that guards against work growing faster than its input (a scan per element on a large file) uses `TEST_WITHIN_GUARD` instead: the unit run keeps it at ten times the bound, which a slow machine does not reach and a blow-up does, and the benchmark holds the bound itself. A check that compares two timings from the same process may stay in the unit run when it is robust. CI does not run the benchmarks, so run `just cpu-budget` before pushing any change to an audio visual, the table or code editor, the text tiles, a Workbench scene or its cost tests, or to a bound itself.

`just ci-like` runs the unit suite the way CI does, without a container: a scratch build in `.tmp/ci` with a prefix that holds no installed copy and media off, a user namespace that maps you to root, Mesa's software renderer, and fonts from the Noto and Adwaita directories only. It runs the tool tests (`python -m unittest discover -s tools/tests`) before it builds. It needs no download; `tools/ci_like.sh` takes `meson test` arguments (`just ci-like font-preview`) and `CI_LIKE_FONTS` for other font directories. It does not reproduce the runner's package versions and Mesa build, real root capabilities, its filesystem (a failing directory order or timing there may not show on yours), or the missing bwrap sandbox; and as mapped root it can write read-only files you own, so a check that a mode refuses access is skipped there, as on CI. Run it before pushing a change to tests or to the test table.

CI runs the full tests and lint on Arch Linux. A separate job uses the latest stable Alpine release to build with the native musl toolchain, run the folder-total and disk-usage suites, and check `--help` and `--version` without Wayland. Its compiler cache has a separate Alpine/musl key. Keep its development packages aligned with [PACKAGING.md](PACKAGING.md). Checkout and cache actions run on the Ubuntu host while Docker runs the Alpine build. This job does not run the graphical application or full tests on musl.

## Releases and signing

Release tags must be annotated OpenPGP-signed tags made by a maintainer listed in [MAINTAINERS.md](MAINTAINERS.md). The full primary fingerprint is the authority; a valid signing subkey bound to that primary key is accepted. A signed commit with a lightweight tag does not satisfy this requirement.

After committing the release's `VERSION`, create and push its signed tag locally:

```sh
version=$(<VERSION)
git -c gpg.format=openpgp tag -s "v$version" -m "Luciole v$version"
git verify-tag "v$version"
git push origin "v$version"
```

The release workflow verifies the tag and its `VERSION` before starting the publication job. It reads the maintainer table, public keys, and verifier from the repository's default branch, independently of the tagged source. Merge signing-policy changes there before using them for a release. The archive is created from the verified commit, and publication checks that the remote tag object has not changed. The `gh release create --verify-tag` option only checks that the remote tag exists; the OpenPGP verification is a separate required job.

Public keys live in `.github/release_keys/<lowercase-primary-fingerprint>.asc`, with exactly one armored public key for each row in `MAINTAINERS.md`. CI verifies their full primary fingerprints offline in an isolated keyring; it does not fetch keys from a keyserver, trust a GitHub badge, or use maintainers' private keys. Missing, invalid, expired, revoked, or unapproved tag signatures stop publication. The default branch and release workflow remain repository trust boundaries and should receive the same review as the maintainer policy.

To add, rotate, or remove a signing key, update the maintainer table and corresponding public key files together. As required by `MAINTAINERS.md`, sign that change's commit with a key approved **before** the change, and have reviewers check that signature against the previous list. A newly added key cannot authorize its own addition. Current default-branch policy applies to release reruns too, so a removed key no longer authorizes publication of an older tag.

The Release signing checks workflow validates public keys against the maintainer table on pull requests and pushes to main or master, including changes only to `MAINTAINERS.md`. To check the policy and a signed tag locally, use GnuPG, Git and Python 3:

```sh
python3 .github/workflows/scripts/verify_release_tag.py check-policy --policy .
python3 .github/workflows/scripts/verify_release_tag.py verify \
  --policy . --repository . --tag "v$(<VERSION)" \
  --expected-commit "$(git rev-parse HEAD)"
```

The local `--policy` directory must be a checkout of the trusted policy, independently reviewed from the tag being checked. Verification uses a temporary keyring and leaves the maintainer's own keyring untouched.

A successful verification publishes a GitHub release with `luciole-v<VERSION>.tar.gz` and the identical `luciole-latest.tar.gz`. Both include the application source, `lib/` and required assets. These source archives omit Git/GitHub metadata and Nix packaging files. Check the Release workflow in Actions for the verification and publication jobs.

This workflow change enforces tag signatures only. It does not create OpenPGP signatures for the generated release archives; those artifacts remain subject to the signature requirements in `MAINTAINERS.md` and must not be described as maintainer-signed archives.

## Contribution Rules

### One change per pull request

Keep each pull request to a single feature, fix, or refactor. Unrelated changes, including drive-by cleanups and formatting of untouched code, go in separate pull requests so each can be reviewed and reverted on its own.

## Commit Messages

Use [Conventional Commits](https://www.conventionalcommits.org/): `type(scope): summary`, or `type: summary` when no scope helps, with lowercase types such as `feat`, `fix`, `refactor`, `chore`, `test`, or `docs`. Keep the summary concise, imperative, and specific.

Default to the summary line alone. Add a body only when it carries information a reader would otherwise miss: a non-obvious root cause, a constraint that forced the approach, a behavior change users will notice, or a `Fixes #N` reference. Do not restate the diff or list touched files.

Commits are authored by the person who makes them, and that person is responsible for every line in them. Do not add credit trailers for tools (`Co-authored-by`, `Generated-by`, `Assisted-by`) or "Generated with" footers. Squash merges keep only the PR title and `Co-authored-by` lines, so CI checks those.
