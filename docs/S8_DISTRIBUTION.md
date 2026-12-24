# S8 — macOS port and first distribution (investigation and plan)

Status: **proposal for the developer's review, 2026-12-24.** Nothing in this document has been implemented. No dependency was installed, no licensing file was created, no package was built and nothing was published. All decisions below that are marked "Decision" need the developer's approval before work starts (CLAUDE.md, Workflow).

How the claims are labelled:

- **Seen** means read in this repository (file and line given).
- **Believed** means taken from general knowledge of macOS or the toolchains, not checked here, and must be confirmed on the M4 Mac. The first milestone after the toolchain is set up (M1) is a set of small spikes that settle every item marked **Verify**.
- Where the web was consulted, the source is named.

## 1. Decisions already made

| Topic | Decision |
|---|---|
| License | MIT |
| First platform | macOS Apple Silicon (arm64), developed and validated on an Apple M4 |
| Second platform | Linux x86_64 |
| Format | `.tar.gz`, from GitHub Releases, installed by manual extraction |
| Not wanted | DEB, RPM, AppImage, DMG, graphical installers, package-manager integration |
| Deferred | Intel Mac. Windows is outside the current scope |
| Principle | Simple distribution, few runtime dependencies for the user |

REQUIREMENTS.md PLAT-1 currently says "Ben targets Linux, macOS and Windows". It should be reworded to match the decision above when the macOS work is approved (proposal, not done).

## 2. Current macOS compatibility assessment

Size of what is being ported: about 65,000 lines of C++ across five libraries and one executable, 1198 automated tests, built today with GCC 15.2 and CMake 4.2 on Ubuntu. The code is POSIX-heavy and already avoids most Linux-only facilities, and ARCHITECTURE.md already records a macOS design note (the session directory, `$TMPDIR`, the bash 3.2 problem). The work is concentrated in a small number of places.

Summary by the areas you listed:

| # | Area | Verdict | Notes |
|---|---|---|---|
| 1 | Linux-specific code | **Small, well-defined set** | Section 3. About a dozen call sites in ten files |
| 2 | C++23 compiler and library | **Probably fine; one real risk** | Apple Clang with libc++. `std::jthread` and `std::stop_token` are used widely (event loop, workers, `ben-ai`). In upstream libc++ they were experimental until LLVM 20 ([libc++ commit "Make std::jthread supported in non-experimental mode"](https://lists.llvm.org/pipermail/libcxx-commits/2024-September/091245.html)). Whether the Xcode on the Mac exposes them without `-fexperimental-library` is **Verify** (M1 spike). Everything else used (`std::expected`, `std::format`, `std::span`, `<=>`, `std::unreachable`, `std::to_underlying`, `std::views::split`) is C++23 library surface that recent libc++ has. No `std::print`, `std::generator`, `std::flat_map`, `std::ranges::to`, `std::chrono::parse` or modules were found |
| 3 | Apple Clang and CMake | **Compatible** | CMake 3.28 minimum; Homebrew provides current CMake. Warning flags are already guarded for GNU and Clang. Sanitizers: ASan and UBSan are available in Apple Clang; TSan is believed available on arm64; leak detection under ASan on Apple Silicon is **Verify** |
| 4 | Boost and other dependencies | **Light** | Boost is used only for `boost/uuid/time_generator_v7.hpp` (`ben-data/src/database.cpp:3`): header-only, nothing to link or ship. The other libraries are in section 5 |
| 5 | Bash | **Needs a new bash and better discovery** | See 2.5 |
| 6 | Keychain | **New implementation needed** | `KeyStore` is already a clean seam. See 2.6 |
| 7 | PTY, terminal, signals, processes | **Mostly portable; three things to verify before anything else** | See 2.7 |
| 8 | Shelf rendering and restoration | **Expected portable; verify on Terminal.app** | Uses scroll regions, cursor-position reports, index and reverse index, `ESC[J`, no terminal emulator. The S7 lesson (a redraw erasing the shelf) shows these only fail visibly in a real terminal, so a real-terminal pass is required |
| 9 | Keyboard shortcuts | **Needs measurement and one decision** | See 2.9 |
| 10 | ONNX Runtime and embeddings | **Not needed by the product today** | The `ben` executable does not link `ben-embeddings` (Seen: no CMake or source reference outside the library and its tests). It can be left out of the first release. Decision D4 |
| 11 | Configuration, paths, permissions | **Works as is** | `~/.config/ben/settings.toml` through `XDG_CONFIG_HOME` or `HOME` (`config.cpp:463-494`). Decision D5 |
| 12 | Tests | **About 16 test files touch Linux-only calls** | Section 4 |
| 13 | Signing, notarization, Gatekeeper | **Required for a good user experience** | Section 6.4. Decision D3 |

### 2.5 Bash

- Ben needs bash 4.4 or later (`kMinimumBash`, `bash_version.hpp:32`; the integration script checks it again at its line 38) and refuses an older one with a clear message. macOS ships bash 3.2 as `/bin/bash` (**Believed**), so Ben cannot work with the system bash. Homebrew's `bash` formula is 5.3 (it lists the 5.3 patch series; [formulae.brew.sh/formula/bash](https://formulae.brew.sh/formula/bash)).
- Discovery today is `bash` looked up on `PATH` (`bash_version.cpp`, `check_bash_version`). On a Mac, `/usr/bin` or `/bin` often comes before `/opt/homebrew/bin`, so a user who ran `brew install bash` can still get the old one. Proposal: if the first `bash` found is too old, try the usual Homebrew locations (`/opt/homebrew/bin/bash`, then `/usr/local/bin/bash`) before failing, and keep the existing message, naming `brew install bash`. A `bash` setting could be added later if needed. This is a user-visible change, so Decision D6.
- **Do not bundle bash.** It is GPLv3, large, needs its own updates, and Ben only runs it as a separate program.
- The integration script uses `od`, `tr`, `sed` and `printf` (`readline-integration.bash:183,222,246`). On macOS these are the BSD versions. `od -An -v -tx1` and `sed 's/../\\x&/g'` are expected to work (**Verify**; the script's tests run it against real bash, so they will show it).
- The script reads `~/.bashrc` only (`readline-integration.bash:42`). Many Mac bash users keep settings in `~/.bash_profile`. Document this; do not change it in S8.
- Ben wraps bash, not zsh, which is the macOS default shell. The README must say so plainly: the user's zsh configuration does not apply inside Ben.

### 2.6 macOS Keychain in place of libsecret

- Seen: `credentials.cpp` (266 lines) is the only user of libsecret and GLib. `KeyStore` (`credentials.hpp`) is a virtual seam with `get()` and `set()`, and tests already use an in-memory fake. Ben's entry has service `ben` and user `anthropic-api-key`.
- Proposal: a second `OsKeyStore` implementation in a separate file for macOS, using the Security framework's C API (`SecItemAdd`, `SecItemCopyMatching`, `SecItemUpdate`; class `kSecClassGenericPassword`, service `ben`, account `anthropic-api-key`). It needs `-framework Security -framework CoreFoundation` only, no Objective-C, no third-party library. CMake chooses the file with `if(APPLE)`, and `PkgConfig::LIBSECRET` is required only on Linux. Linux code is unchanged.
- Not acceptable: the `security` command-line tool with the key as an argument (the key would show in the process list).
- **Upgrade behaviour is the real design issue.** A Keychain item created by a program is, by default, readable without a prompt only by that program's code identity (**Believed**). A binary that is unsigned, ad-hoc signed or signed with a different identity on the next release can trigger "allow access" prompts, or fail, after an upgrade. A stable Developer ID signature (section 6.4) is the fix. The M3 milestone must test this: save a key with build A, replace the binary with build B signed the same way, read the key.
- Tests must never touch the user's real Keychain. Use a unique test service name and an opt-in switch, as the Linux test does with `BEN_TEST_SECRET_SERVICE=1`, and delete the item afterwards.
- `set` must replace an existing key and `get` must not log or print it (CFG-5, the credential rules in CLAUDE.md).

### 2.7 PTY, terminal control, signals, processes

Things that need work (code), then things that need verification (behaviour).

Code (Seen):

- `<pty.h>` and `openpty` (`shell_session.cpp:4,102`): on macOS the header is `<util.h>`.
- `pipe2` (`signal_watcher.cpp:74`, `bash_version.cpp:112`, and in tests): not on macOS (**Believed**). Replace with a helper that does `pipe` plus `fcntl` for close-on-exec and non-blocking, with `pipe2` kept on Linux.
- `eventfd` (`stop_signal.cpp:4,14`): Linux only. A self-pipe gives the same behaviour: write one byte to raise, readable means raised.
- `getrandom` (`random_hex.cpp:3,18`): use `getentropy` or `arc4random_buf` on macOS.
- `strerrorname_np` (`child_command.cpp:59`): a glibc extension. On macOS use the number or a small table.
- `posix_spawn_file_actions_addclosefrom_np` (`shell_session.cpp:159`, `review_editor.cpp:305`): glibc 2.34. I could not confirm it exists on macOS. A search found it documented for Solaris, illumos and FreeBSD, and Apple's own mechanism for the same job is `POSIX_SPAWN_CLOEXEC_DEFAULT` (**Believed**). All Ben's descriptors are already created close-on-exec, so this is belt and braces; the macOS version may be a different mechanism or a documented reliance on close-on-exec. **Verify**.
- `posix_spawn_file_actions_addchdir_np` (`shell_session.cpp:155`): believed available since macOS 10.15. `POSIX_SPAWN_SETSID` (`shell_session.cpp:150`) is defined in Apple's `spawn.h` and was reported to need macOS 10.15 or later ([Haskell `process` source note](https://hackage.haskell.org/package/process-1.6.25.0/candidate/src/cbits/posix/posix_spawn.c)). **Verify** both with the SDK.
- `/etc/os-release` for the machine fingerprint (`platform_facts.cpp:249`): see below.
- `locale "C.UTF-8"` for character widths (`transcript_view.cpp:23`): macOS probably has no `C.UTF-8` locale (**Believed**). If `newlocale` fails, the width function returns -1 and wide characters (CJK, emoji) in the shelf may be laid out wrongly. **Verify**; fix is to try `en_US.UTF-8` as a fallback or use a built-in width table.

Behaviour to verify first, because everything else depends on it (M1 spikes):

1. **Controlling terminal.** `ShellSession::start` makes the PTY slave bash's controlling terminal by opening it by name in a new session (`shell_session.cpp`, the comment above the file actions): this is Linux behaviour. BSD-derived systems normally require an explicit `ioctl(TIOCSCTTY)` (**Believed**; macOS behaviour **Verify**). If it does not work, bash starts without job control and Ben fails at its core. Fallback options: `forkpty`/`login_tty` before any thread is started, or a small re-exec step. This is the highest-risk item in the port.
2. **`poll()` on terminals and PTYs.** Ben polls the keyboard descriptor (`event_loop.cpp:125,179,256`), the PTY master (`event_loop.cpp`, `pty_writer.cpp:47`) and `/dev/tty` (`secret_prompt.cpp:213`). It is a known macOS limitation that `poll`/`kqueue` do not work on `/dev/tty` (**Believed**; libuv special-cases it). If it applies, use `select` for those descriptors or poll the inherited standard input instead. **Verify**.
3. **End of the PTY.** `read_some` treats any error or zero as the end (`event_loop.cpp:141`), so EIO on Linux and end-of-file on macOS are both handled. Still verify that Ben notices bash exiting promptly and that `exit` and Ctrl+D (R5) restore the terminal.

Portable as written (Seen): `termios`, `cfmakeraw`, `TIOCGWINSZ`/`TIOCSWINSZ`, `tcsetpgrp`, `mkfifo`, `getpwuid_r`, `sigaction`-style handling, `pthread_sigmask`, `SIGWINCH`/`SIGHUP`/`SIGTERM` handling, `/dev/tty` and `/dev/null` opens, and `tput` as a size fallback.

Machine fingerprint (FP-1): ARCHITECTURE.md already says `Darwin` is shown as `macOS`. Kernel and architecture come from `uname` (`arm64` instead of `aarch64`). The distribution and version field needs a non-Linux source: `sysctlbyname("kern.osproductversion")` returns the macOS version without starting a program, which keeps FP-1 and its "no other program is started" statement true. No user, host or network detail is added.

Session directory: `SessionDir` uses `$TMPDIR` (Seen: `session_dir.cpp:25`), which on macOS is a per-user `0700` directory under `/var/folders` (ARCHITECTURE.md, platform notes). No `/proc`: the note there says `ps eww` can show another process's environment to the same user, which is why the token travels in a file. The security tests that read `/proc/<pid>/environ` need a macOS equivalent (section 4).

### 2.9 Keyboard shortcuts

- AI shortcut `Ctrl+]` (byte `0x1d`) is expected to reach the program in Terminal.app and iTerm2 (**Believed**; **Verify**, by the procedure at ARCHITECTURE.md line 554).
- `Ctrl+Space` is a supported alternative, but on macOS it is by default the "previous input source" shortcut and may never reach the terminal (**Believed**). The README should say not to choose it unless the system shortcut is disabled.
- The shelf focus key `F7`: on Apple keyboards the top row is media keys unless the Fn key is held or "Use F1, F2, etc. keys as standard function keys" is on (**Believed**). New users will not get F7 without that. Decision D7: keep F7 and document, or add a second default on macOS.
- Recall uses `Ctrl+Up` and `Ctrl+Down` (REQUIREMENTS AIH-6). macOS assigns these to Mission Control and App Exposé by default (**Believed**), so they may be swallowed before the terminal sees them. Same decision, D7. Ben's own rule (ASK-10) already requires keys to be verified per terminal, and ARCHITECTURE.md line 579 records that macOS terminals were not measured.
- The Option key sends special characters unless the terminal is set to treat it as Meta. Ben's keys do not depend on Option today. Verify that no documented shortcut uses Alt.
- Terminals to validate, mirroring S7's two: Terminal.app (the default) and the VS Code integrated terminal on macOS. iTerm2 is optional.

## 3. Source files and components needing change

"Isolate" means a small function or file selected by `#ifdef` or by CMake `if(APPLE)`, behind an unchanged interface, so the Linux build is byte-for-byte the same code path.

| File | Linux-specific item | Change | Type | Risk |
|---|---|---|---|---|
| `ben-shell/src/shell_session.cpp` | `<pty.h>`, `openpty`, controlling terminal by open-by-name, `addchdir_np`, `addclosefrom_np`, `SETSID` | Include per platform; verify or replace the controlling-terminal step; closing of inherited descriptors | Conditional, possibly platform-specific | **High** |
| `ben-shell/src/review_editor.cpp` | `addclosefrom_np` (line 305) | Same helper as above | Conditional | Medium |
| `ben-shell/src/stop_signal.cpp` and `.hpp` | `eventfd` | Self-pipe | Platform-specific (or use the pipe on both) | Low |
| `ben-shell/src/signal_watcher.cpp`, `bash_version.cpp` | `pipe2` | One shared `make_pipe` helper | Conditional | Low |
| `ben-shell/src/random_hex.cpp` | `getrandom` | `getentropy` or `arc4random_buf` | Conditional | Low |
| `ben-shell/src/child_command.cpp` | `strerrorname_np` | Number or table | Conditional | Low |
| `ben-shell/src/platform_facts.cpp` | `/etc/os-release` | `sysctlbyname` on macOS | Platform-specific | Low |
| `ben-shell/src/transcript_view.cpp` | `newlocale("C.UTF-8")` | Fallback locale or built-in width table | Conditional | Medium (display) |
| `ben-shell/src/event_loop.cpp`, `pty_writer.cpp`, `terminal.cpp`, `ben/src/secret_prompt.cpp` | `poll` on `/dev/tty` and PTYs | Only if the spike shows it fails | Conditional | **High until verified** |
| `ben-shell/src/bash_version.cpp`, `run.cpp` | `bash` found on `PATH` only | Homebrew fallback locations, message | Shared code, user-visible | Medium |
| `ben/src/credentials.cpp`, `ben/CMakeLists.txt` | libsecret, GLib, `pkg_check_modules` | New `credentials_macos.cpp` (Security framework); libsecret only on Linux | Platform-specific | Medium |
| `ben-shell/src/sensitive_data.cpp` | Heuristics list Linux paths such as `/proc/*/environ` | Optional: add macOS items (`~/Library/Keychains`, `security ... -w`, `defaults read`). Best effort, as for all detection | Shared | Low |
| `CMakeLists.txt`, `ben-embeddings/`, `ben-data/` | `find_package(GTest REQUIRED)` at the top; `ben-embeddings` needs ONNX headers and utf8proc just to configure | Options `BEN_BUILD_TESTS` and `BEN_BUILD_EMBEDDINGS`; `find_package(GTest)` only when tests are on | Shared build change | Low |
| `ben/src/cli.cpp`, `CMakeLists.txt` | No `ben --version` | Version from CMake `project(VERSION)`, shown by `ben --version` | Shared, user-visible | Low |
| Top-level `CMakeLists.txt` | No install or packaging target | A `install()` rule (binary, README, LICENSE, notices) | Shared | Low |

Seen to be portable and needing no change: `ben-ai` (libcurl, nlohmann_json, no OS calls beyond sockets through curl), `ben-models`, `ben-data` (SQLite and header-only Boost), the readline integration script (apart from the checks above), the transcript and shelf rendering code, and the settings code.

## 4. Existing automated tests needing adaptation

| Area | Files | What is Linux-specific | Plan |
|---|---|---|---|
| PTY creation | `ben-shell/tests/terminal_test.cpp`, `run_test.cpp`, `review_editor_test.cpp`; `ben/tests/terminal_menu_test.cpp`, `setup_test.cpp`, `secret_prompt_test.cpp` | `<pty.h>`, `openpty`, `forkpty`, `ptsname`, `TIOCSCTTY` | Shared include shim; verify `forkpty` semantics |
| `pipe2` | `review_editor_test.cpp`, `event_loop_test.cpp`, `ben/tests/*` (six files) | Linux call | Use the same `make_pipe` helper |
| `accept4` | `ben-ai/tests/curl_transport_test.cpp` | Local fake HTTP server | `accept` plus `fcntl` |
| `/proc` | `shell_session_test.cpp`, `init_script_test.cpp`, `review_editor_test.cpp`, `sensitive_data_test.cpp` | The "session token is not in the environment" checks read `/proc/<pid>/environ`, `/proc/self/environ`, `/proc/$$/status` | These are security tests (the token and descriptor-leak rules). Do not skip them silently: provide a macOS version using `ps eww -o command= -p <pid>` and `lsof`/`ps` where there is a way, and mark any that cannot be reproduced as documented skips with a reason, reviewed by the developer |
| Locale | `line_access_test.cpp:372`, `prompt_test.cpp`, `transcript_test.cpp` | `C.UTF-8` | `en_US.UTF-8` on macOS (**Verify** it exists on the Mac) |
| Terminal behaviour | `cli_test.cpp`, `event_loop_test.cpp`, `transcript_test.cpp` | `tmux -u -L ...`, `LC_ALL=C.UTF-8` | `brew install tmux`; locale as above; the tests skip when tmux is missing |
| Fingerprint | `fingerprint_test.cpp`, `platform_facts_test.cpp` | `os-release` parsing | Keep; add a macOS case |
| Credentials | `credentials_test.cpp` | libsecret | Opt-in real-Keychain test with its own service name; fake store otherwise |
| Strings that mention `x86_64-linux` | `sensitive_data_test.cpp` | Test data only | None |

The suite also assumes `/bin/sh` scripts, `bash` 4.4 or later on `PATH` (tests that start real bash) and `nano`/`vi`. The Mac needs `brew install bash`, and bash must be first on `PATH` for the test run.

## 5. Dependency and licensing assessment

### 5.1 Dependencies

| Component | Used by | How linked today (Linux) | macOS source | In the archive? |
|---|---|---|---|---|
| libcurl | `ben-ai` | dynamic | The SDK's system libcurl, which gives the user's Keychain trust store for HTTPS and nothing to bundle. Ben uses `CURLOPT_PROTOCOLS_STR`, which needs libcurl 7.85 or later; **Verify** the system version and TLS backend with `curl -V` | No |
| SQLite | `ben-data` | dynamic | System `libsqlite3` in the SDK. Ben uses `PRAGMA secure_delete` and `foreign_keys`; **Verify** that the SDK version supports what the code uses | No |
| libc++ and libSystem | everything | libstdc++ today | System, always present | No |
| nlohmann_json | `ben-ai`, tests | header-only | `brew install nlohmann-json`, compiled in | No (notice only) |
| toml++ | `ben` settings | header-only | `brew install tomlplusplus`, compiled in | No (notice only) |
| Boost (UUID v7 header) | `ben-data` | header-only, needs 1.86 or later | `brew install boost` (the formula page lists 1.92; [formulae.brew.sh/formula/boost](https://formulae.brew.sh/formula/boost)), compiled in | No (notice only) |
| libsecret, GLib | credentials | dynamic | Not used on macOS; replaced by the Security and CoreFoundation frameworks (system) | No |
| utf8proc, ONNX Runtime | `ben-embeddings` only | `dlopen` for ONNX | Not needed while `ben` does not link embeddings | No (D4) |
| GoogleTest | tests | dynamic/static | `brew install googletest`, build-time only | No |
| clang-format | development | n/a | `brew install clang-format` or the Rider copy used on Linux | No |
| bash 4.4 or later | runtime | the user's | `brew install bash` (prerequisite) | **No: not bundled** |

Result: on macOS the `ben` binary would link only system libraries (libSystem, libc++, libcurl, libsqlite3, and the Security and CoreFoundation frameworks). Everything else is compiled in as headers. The runtime prerequisite is bash 4.4 or later. For comparison, today's Linux debug binary loads about 55 shared objects through libcurl and libsecret.

### 5.2 MIT licensing and third-party obligations

- Add a `LICENSE` file with the MIT text and a copyright line. **No LICENSE exists in the repository yet** (Seen), and nothing has been created. The copyright holder wording is a decision for the developer (D2).
- Ben's own source files do not carry license headers today. This is acceptable for MIT; adding SPDX lines is optional and out of scope.
- Third-party notices to compile into `THIRD_PARTY_NOTICES` for the first macOS archive:

| Component | License | Obligation if only the compiled program is distributed |
|---|---|---|
| nlohmann_json | MIT | Keep the copyright and permission notice with copies |
| toml++ | MIT | Same |
| Boost (UUID, headers) | Boost Software License 1.0 | No notice required for machine-executable output; include it anyway for completeness |
| libcurl, SQLite, libc++, libSystem | System components, not redistributed | None for the archive |
| bash | GPLv3 | Not distributed. Ben runs it as a separate program. If it is ever bundled, GPLv3 source obligations apply |
| ONNX Runtime, utf8proc (and the embedding model) | MIT, MIT with Unicode data terms, model terms | Only if embeddings are shipped. Not in the first release |

- The exact license texts and version numbers must be copied from the installed packages when `THIRD_PARTY_NOTICES` is written (M7). This table is a plan, not a legal review.
- The product refers to Anthropic's API and model names. The README should state that Ben is not affiliated with or endorsed by Anthropic, and that the user supplies their own API key. Check Anthropic's current usage and branding terms before the first release (D2).
- The untracked `ben/` directory is a separate reference project. It is not part of any archive and must not be added, modified or mentioned in distributed files.

## 6. Distribution design

### 6.1 Archive

First artifact: `ben-<version>-macos-arm64.tar.gz`, extracting to `ben-<version>/`:

```
ben-<version>/
    ben
    README.md
    LICENSE
    THIRD_PARTY_NOTICES
```

The four files are sufficient. Nothing else is genuinely required: the readline integration script is compiled into the binary (Seen: `integration_script.hpp.in` embeds `readline-integration.bash`), there are no data files, and settings are created on first use outside the install location. Not needed: shared libraries, a config template, a man page or a version file. The README replaces them with a short install, prerequisites (bash 4.4 or later, how to get it) and uninstall section, and the known limitations from S7.

### 6.2 Linking

| Option | Verdict |
|---|---|
| Fully static executable | Not possible on macOS. Not wanted |
| Dynamic against system libraries (libSystem, libc++, system libcurl and SQLite, frameworks), headers compiled in | **Recommended.** One file, no bundled libraries, the system's own TLS trust, security updates from Apple |
| Static libcurl or SQLite from Homebrew | Larger, needs OpenSSL or similar and a CA bundle, more notices and more to patch. Not recommended |
| Bundling `.dylib` files beside `ben` | Needs `@rpath` handling, signing of each library, more to go wrong. Not recommended |

Set a deployment target explicitly (`CMAKE_OSX_DEPLOYMENT_TARGET`) and build with `CMAKE_OSX_ARCHITECTURES=arm64`. Because libc++ marks some standard library features as available only from a given macOS version, the deployment target must be at least what the code needs. Proposal: **macOS 15.0 minimum** (M4 Macs cannot run anything older, and the first release needs no more compatibility than the developer's hardware). Decision D8.

### 6.3 Installation without administrator rights

- `tar xzf ben-<version>-macos-arm64.tar.gz`, then copy `ben` to `~/.local/bin` (or any directory on `PATH`) with `mkdir -p ~/.local/bin && cp ben-<version>/ben ~/.local/bin/`. No `sudo`, no system directory, no installer.
- Upgrade: replace the file. Uninstall: delete the file, optionally `~/.config/ben/`, and the Keychain item `ben`.
- Settings (`~/.config/ben/settings.toml`) and the API key (the Keychain) are outside the install location, so an upgrade does not touch them. The session database is in memory only. What can break across upgrades is the Keychain access (section 2.6), which is why a stable signing identity matters.

### 6.4 Signing, notarization and Gatekeeper (Believed; verify against Apple's current documentation before M7)

- An arm64 program must carry at least an ad-hoc signature to run; the linker adds one, so a locally built binary runs.
- A file downloaded in a browser gets the `com.apple.quarantine` attribute, and Gatekeeper then refuses an unsigned or non-notarized program ("cannot be opened because the developer cannot be verified"). A file fetched with `curl` normally does not get the attribute. An unsigned first release can work around this with `xattr -d com.apple.quarantine ben`, which is poor for a public release.
- Proper route: an Apple Developer Program membership (paid, yearly), a Developer ID Application certificate, `codesign --options runtime --timestamp`, and `xcrun notarytool submit ... --wait` on a ZIP of the signed binary (notarization does not accept a `.tar.gz`; a bare command-line binary cannot be stapled, so Gatekeeper checks the notarization online on first run). The hardened runtime needs no entitlements for what Ben does today (no JIT, no `dlopen` of unsigned libraries; ONNX Runtime would change that if embeddings are shipped later).
- The signed binary then goes into the `.tar.gz`. The tarball itself is not signed; the SHA256 file covers integrity.
- Decision D3: pay for the Developer ID and notarize the first public macOS release (recommended), or ship unsigned as "developer preview" with the `xattr` instruction.

### 6.5 Versioning and checksums

- Semantic versioning from `0.1.0`. One version source: `project(ben VERSION x.y.z)` in CMake, compiled into the program and shown by a new `ben --version`, matching the Git tag `vX.Y.Z` and the archive name. Do not put a version in the user's settings file.
- Each release carries `ben-<version>-checksums.txt` produced with `shasum -a 256` (macOS) or `sha256sum` (Linux), one line per archive, uploaded to the GitHub Release by the developer. Optionally also sign the checksum file.
- Archive hygiene: build the tarball with fixed ownership and no macOS extended-attribute or AppleDouble files (`COPYFILE_DISABLE=1`, no `._*` entries), sorted entries and a fixed modification time so a rebuild is comparable.
- Claude does not run any remote operation. The developer uploads to GitHub Releases manually (CLAUDE.md, Git policy). A local `scripts/package` script would only produce files.

### 6.6 Testing on a clean Mac

A Mac without Xcode, Command Line Tools or Homebrew proves that the archive has no hidden build-time dependency:

1. Preferably a second Mac or a fresh macOS user account (a virtual machine with Apple's Virtualization framework is an option) with only `brew install bash` done, or with a separately downloaded bash.
2. Download the archive the way a user would (browser, so it is quarantined), verify the checksum, extract, run `ben --version`.
3. `otool -L ben` on the build machine must list only `/usr/lib` and `/System/Library/Frameworks` items. `spctl --assess --type execute ben` and `codesign --verify --strict` pass.
4. Run the short validation list from the acceptance criteria (section 9).

## 7. Recommended Mac development environment and exact prerequisites for the M4

Do not install anything until M1 is approved. This is the list to prepare.

| Item | Version or source | Why |
|---|---|---|
| macOS | Current release on the M4 (15 or later) | Deployment target and SDK |
| Xcode Command Line Tools (`xcode-select --install`) or full Xcode | Current at the time; reports Apple Clang 17 or later (**Verify** with `clang++ --version`) | Compiler and libc++. The full Xcode app is needed only for some profiling tools; the Command Line Tools are enough to build |
| Homebrew | `/opt/homebrew` prefix | Package source |
| Build tools | `brew install cmake ninja pkg-config` | CMake 3.28 or later is required; `pkg-config` is needed only while libsecret lookup remains in the shared CMake files |
| Libraries | `brew install boost nlohmann-json tomlplusplus googletest` | Header-only or build-time only |
| Runtime and tests | `brew install bash tmux` | bash 5.x first on `PATH`; tmux for the 13 tmux tests |
| Formatting | `brew install llvm` or `clang-format` | Match the project's `.clang-format` (`clang-format --dry-run --Werror`) |
| Not needed in M1 to M6 | utf8proc, onnxruntime | Embeddings are not linked |
| Terminals | Terminal.app, VS Code (the same two roles as S7), iTerm2 optional | Validation |
| IDE | CLion (it already generates `cmake-build-debug`) or VS Code with the C++ and CMake extensions | Developer's choice |
| Setup | `export CMAKE_PREFIX_PATH=$(brew --prefix)`; make sure `$(brew --prefix)/bin` is before `/usr/bin` in `PATH` | Finds Homebrew headers and the new bash |
| Test isolation | Run test builds with a throw-away `HOME`, as on Linux; the Keychain test uses its own service name | Never touch the real settings or Keychain |

**Recommended checks of the machine (no installation):** `sw_vers`, `uname -m`, `clang++ --version`, `xcrun --show-sdk-version`, `bash --version`, `curl -V`, `sqlite3 --version`, `brew --version`. Their output answers several Verify items.

Optional preflight on the existing Linux machine, before the Mac is involved: build with Clang and libc++ (`-stdlib=libc++`) to find standard-library gaps (for example `jthread`) on a platform where the Linux baseline can be compared directly. Clang is not installed here; installing it needs your approval.

## 8. Proposed implementation milestones

Each milestone is small, approved separately, builds and passes its tests, and ends with the working tree handed back (CLAUDE.md, Workflow). The Linux suite is run in full at the end of every milestone that touches shared code.

| # | Milestone | Content | Exit criterion | Size |
|---|---|---|---|---|
| M0 | Close S7 on Linux | Commit the S7 work, documentation updates, tag the validated baseline (section 10) | Developer approval; clean tree | S |
| M1 | Mac toolchain and spikes | Set up the Mac (section 7). Small throw-away programs, not in the repository, that settle every **Verify**: controlling terminal via `posix_spawn`, `poll` on `/dev/tty` and PTYs, `C.UTF-8` and `en_US.UTF-8`, `addclosefrom_np`/`addchdir_np`/`SETSID` in the SDK, `jthread` without the experimental flag, system libcurl and SQLite versions, `od`/`sed`/`tr` behaviour | A short results table appended to this document and decisions D6 to D8 settled | S to M |
| M2 | Shared build changes | `BEN_BUILD_TESTS` and `BEN_BUILD_EMBEDDINGS` options, `if(APPLE)` for libsecret, `make_pipe`, `random_bytes`, error-name helper, a descriptor-closing helper. Linux behaviour unchanged | Linux suite 1198 of 1198 and sanitizers still clean; Mac configures | M |
| M3 | Compile and link on the Mac | Include shims, `eventfd` replacement, fingerprint source, locale fallback | `ben` links on the Mac; library tests that need no PTY pass | M |
| M4 | PTY and shell on the Mac | Whatever M1 showed is needed for the controlling terminal, polling and process control. Bash discovery fallback (D6) | A real bash session runs inside Ben on the Mac; the ben-shell tests pass or have documented skips | M to L |
| M5 | Keychain | `credentials_macos.cpp`, tests, upgrade-identity test | Save, read, replace and upgrade-with-same-identity work; no prompt loop; the real Keychain is never touched by tests | M |
| M6 | Test suite on the Mac | The adaptations in section 4, with ASan, UBSan and (if available) TSan | Same pass count as Linux except documented, reviewed skips | M |
| M7 | Terminal validation | A reduced S7 matrix in Terminal.app and VS Code: shelf open and close, resize, scrolling, Vim, restoration, the keys of section 2.9, Unicode widths. Real-API checks with synthetic data | The acceptance criteria of section 9 | M |
| M8 | Packaging and release | `--version`, install rules, README, LICENSE, THIRD_PARTY_NOTICES, signing, notarization (D3), archive, checksums, clean-Mac test | `ben-0.1.0-macos-arm64.tar.gz` and its checksum pass the clean-Mac test. The developer publishes it | M |
| M9 | Linux x86_64 archive | Section 11 | Passes the clean-VM test | M |

Dependencies: M1 comes first and can change the sizes of M3 and M4. M5 can overlap with M4.

## 9. Acceptance criteria for the first macOS release

Mandatory:

1. Builds from a clean checkout on the M4 with the documented prerequisites; no compiler warnings under `-Wall -Wextra -Wpedantic`; `clang-format --dry-run --Werror` clean.
2. The automated suite passes on the Mac except for documented, reviewed skips. ASan and UBSan runs are clean. A TSan run is clean where the toolchain supports it.
3. The Linux suite is unchanged: 1198 of 1198 pass with the Linux sanitizers after the shared changes.
4. Every non-negotiable rule in CLAUDE.md still holds on macOS. Specifically re-checked on the Mac: no AI command is ever executed; the session token never appears in the environment or in a child's descriptors; history leaves the machine only after Send; redaction works; review files are `0700`/`0600` and removed; the API key is only in the Keychain and never printed.
5. A real bash session works inside Ben (Terminal.app and VS Code): job control, Ctrl+C, Ctrl+Z, Vim, `exit` and Ctrl+D restore the terminal.
6. The shelf: open and close, scrolling, resize, the header, the small-terminal message, a reply-opened shelf and the Send step with the context preview visible from the first drawing (the S7-4 check, done by looking at the screen).
7. Keys: the AI shortcut works; the shelf and recall keys are either working or documented with a working alternative (D7).
8. The real API: a command suggestion and refinement, a troubleshooting reply, a history Send with redaction, and a follow-up (the S7-3 check), using synthetic data.
9. A key set with `ben set api-key` survives restarting Ben and replacing the binary with a build signed the same way.
10. `ben --version` is correct; the archive has the contents of section 6.1; the SHA256 matches; `otool -L` shows only system libraries.
11. Clean-Mac test passes (section 6.6), including the first-run Gatekeeper experience for the chosen signing route.
12. README documents prerequisites (bash 4.4 or later), install, upgrade, uninstall, known limitations (S7-1, SHF-1, bash only, `~/.bashrc`) and the data Ben sends.

Optional for the first release: iTerm2 validation, embeddings, Intel Macs, a Homebrew formula (later), reproducible builds.

## 10. Moving development onto the Mac: Git sequence and preserving the Linux baseline

All remote operations stay with the developer (CLAUDE.md). Proposed order:

1. **Finish S7 on Linux** (M0). With your approval, commit the S7 work on `dmaroff/feature/ai-shelf-validation` in logical commits, then you push and merge to `master` as with PR #5.
2. **Mark the baseline.** After the merge, create an annotated tag on that `master` commit, for example `linux-baseline-s7` (local; you push it). It records "all 1198 tests pass on Linux, S7 validated". A branch `release/linux-baseline` is not needed; the tag is enough and cannot move.
3. **On the Mac**, clone the repository and create `dmaroff/feature/macos-port` from `master`. Claude Code on the Mac works only on that branch. The `ben/` reference directory is untracked and does not travel; do not copy it.
4. **Keep the Linux machine as the regression gate.** After each macOS milestone, push the branch (you), pull it on the Linux machine, and run the full Linux suite (the same three builds as Stage 1). A milestone is not accepted until both platforms are green. Only one machine edits the working tree at a time (AGENTS.md); the other pulls.
5. **Small, reviewable commits per milestone**, each leaving the Linux build unchanged in behaviour. Platform code goes into clearly named files (`*_macos.cpp`, `*_linux.cpp`, or a small `platform` seam). New files and directories need your approval (CLAUDE.md), so the proposed names are listed with M2 and M3 before they are created.
6. **Merge back to `master` in stages** (M2 first, since it is Linux-neutral; then the rest), so `master` never holds a state that fails on Linux.
7. The release branch for a version, if wanted, is `release/0.1.0` from `master` after M8, and the release tag `v0.1.0` is created on it by the developer.
8. The backup branches (`backup/...`) and the untracked `ben/` directory stay untouched.

Documents to update as the port lands (with approval): REQUIREMENTS.md PLAT-1 (and new platform requirements with stable IDs), ARCHITECTURE.md (platform section, credentials, fingerprint source), README.md, ROADMAP.md (S8 rows), PRODUCT_ROADMAP.md, and CLAUDE.md if a platform rule is added (CLAUDE.md edits need approval).

## 11. Subsequent Linux x86_64 distribution plan

- Same archive layout: `ben-<version>-linux-x86_64.tar.gz`, same checksum file, same installation to `~/.local/bin`.
- **Linking.** The Linux binary depends on libcurl, libsecret and SQLite and through them about 55 shared objects (Seen with `ldd` on the debug build). Fully static is not realistic: libsecret needs the D-Bus Secret Service at run time and glibc's name resolution and TLS need system pieces. Recommended: link `libstdc++` and `libgcc` statically (`-static-libstdc++ -static-libgcc`) so the binary does not depend on the build machine's compiler runtime, keep libcurl, libsecret and SQLite dynamic, and document the packages (Debian/Ubuntu: `libcurl4`, `libsecret-1-0`, `libsqlite3-0`; plus a Secret Service provider such as GNOME Keyring or KWallet). This still honours "no package-manager integration": the user installs ordinary system libraries, not a Ben package.
- **glibc compatibility.** Build in the oldest supported distribution container (for example Ubuntu 22.04 or 24.04, chosen with the developer) so the binary runs on that release and later. Test on a clean VM of each supported distribution.
- Release build type with `-O2`, stripped, no sanitizers. The debug binary is 32 MB; a stripped release is expected to be much smaller (**Verify**).
- Runtime check at startup already exists for bash (4.4 or later; Linux distributions ship 5.x).
- Credentials: Secret Service as today; if none is running the message that already exists applies. Document it.
- Validate with the S7 acceptance matrix on Konsole and VS Code (already done for the source build), re-running the short list after packaging.
- Order: after the macOS release, because the macOS port changes shared code that Linux then inherits.

## 12. Risks and decisions needing your input

Risks, highest first:

| Risk | Why it matters | Mitigation |
|---|---|---|
| Controlling terminal on macOS (2.7 item 1) | Ben's core is a bash on a PTY | First spike in M1; fallback `login_tty` or a re-exec step |
| `poll` on `/dev/tty` and PTYs (2.7 item 2) | The keyboard and secret-entry paths | Second spike; `select` fallback |
| Keychain access across upgrades | Users could be prompted or lose access after an upgrade | Developer ID signing; upgrade test in M5 |
| `jthread` availability | The code uses it widely | Spike; compile flag or toolchain choice |
| Security tests that read `/proc` | They guard the token and descriptor rules | Equivalent `ps`/`lsof` checks, not silent skips |
| macOS system shortcuts swallowing keys | F7, Ctrl+Up and Ctrl+Down may never arrive | Measure; documented alternative (D7) |
| Drawing faults that only a real terminal shows | The S7-4 lesson: a search of the bytes cannot show a redraw that erases the shelf | Use the `VisibleScreen` model and a real-terminal pass on the Mac |
| Gatekeeper and quarantine | Bad first-run experience | Notarize (D3) |
| `C.UTF-8` missing | Wrong widths in the shelf | Fallback locale or table |
| One unexplained S7 observation (29 rows in Vim) | May be terminal-specific | Watch for it on the Mac |
| Time and cost of the Apple Developer Program | Needed for notarization | D3 |

Decisions needed:

| ID | Decision | Recommendation |
|---|---|---|
| D1 | Approve this plan and milestone order (M0 first) | Yes |
| D2 | Copyright holder name for the MIT notice, and a check of Anthropic's terms for naming | You choose the name; a short non-affiliation line in the README |
| D3 | Sign and notarize the first macOS release (paid Developer ID) or ship unsigned as a preview | Sign and notarize; it also stabilises Keychain access across upgrades |
| D4 | Leave `ben-embeddings` out of the first release (and make it a build option) | Yes: not linked into `ben`, so no ONNX Runtime or utf8proc for users |
| D5 | Keep settings at `~/.config/ben/settings.toml` on macOS (not `~/Library/Application Support`) | Keep: one code path, one documented location |
| D6 | Look for bash in the Homebrew locations when the first `bash` on `PATH` is too old | Yes, with the same clear message when nothing suitable is found |
| D7 | Keys on macOS: keep F7 and the recall keys and document the system settings, or give macOS a second default | Decide after M1 measurement; likely a documented alternative for F7 and for recall |
| D8 | Minimum macOS version | 15.0 |
| D9 | Platform code layout (names of new files or a `platform` directory) | Approve at M2, not now |
| D10 | Whether to do the optional Clang and libc++ preflight on Linux | Yes if you are willing to install Clang; otherwise skip |
| D11 | A new system dependency (Security and CoreFoundation frameworks) for the Keychain | Approve at M5; it is a system framework, not a third-party library |

This document is a plan only. No production code, dependency, licensing file or package has been created or changed.
