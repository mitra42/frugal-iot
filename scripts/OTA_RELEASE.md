# Building and publishing OTA firmware

How a release reaches the fleet: rebuild the firmware for the OTA keys an organization's nodes
actually run, and upload it to the server. One organization per run.

Three scripts:

| Script | Where | Does |
|---|---|---|
| `ota_keys.py` | `frugal-iot-demo/scripts/` | Lists every node, its live `ota/key`, and which example and env build it |
| `ota_build.py` | `lib/Frugal-IoT/scripts/` (here) | Builds what the table says, into a staging tree |
| `ota_upload.py` | `frugal-iot-demo/scripts/` | Checks the staging tree and uploads it |

The upload script and `ota_aliases.tsv` sit in the demo, not the library, because they are
specific to one organization and its credentials and must not ship to the library registry.

## What an OTA key is

- A node asks for `SYSTEM_OTA_PREFIX "_" SYSTEM_OTA_SUFFIX` (`system/ota.cpp`), retained as
  `ota/key`. The prefix is the example's directory name; the suffix is normally the env name, lower
  case. `lilygohigrow`'s is `prebuilt` (it is a product, not a board). `sonoff/r2` has none, as it
  has no room for OTA.
- **Rename the env, never the suffix.** The suffix is compiled into deployed nodes, so changing it
  strands every node on the old key. Only the `.ini` knows the env name.
- Examples are mapped to keys with PlatformIO's own `ProjectConfig`, never with regex or awk, which
  misparse `[env:x] ; comment`. Every key maps to exactly one (example, env).
- **The server looks for a binary under `[project, node]`, `['+', node]`, `[project, key]` and
  `['+', key]`, in that order.** So a build under project `+` reaches every project, and a binary
  pinned to a node id outranks any key.

**Aliases**, in `scripts/ota_aliases.tsv`: when a key is renamed, nodes still ask for the old one,
so the binary is published under both. The same mechanism moves every node on a key to another
example. First match wins, so a specific rule goes above a general one. Aliases retire themselves:
a node that takes the update reports the new key, and once no node reports the old one, delete
the line. Use an alias when every node on a key should move, and a pinned node (`target_node`) when
only one should. Pinned rows never retire, so they are listed on every run.

## Secrets and debug flags

| File | Holds | Reaches a release build? |
|---|---|---|
| `platformio-secrets-local.ini` | `SYSTEM_MQTT_ENROL_SECRET`, server, org | **Yes**, through `--secrets` |
| `platformio-local.ini` | debug flags, `upload_port`, `monitor_port` | **Never** |

Both match `extra_configs = *-local.ini` and neither is committed. Define `build_flags_local` in
exactly one of them: a value is replaced, not merged, so whichever loads last wins.

The examples' committed `platformio.ini` files should have no `*_DEBUG` flag active, which makes a
staged build a release build by construction. Check before a release:
`grep -n '^[^;]*-D [A-Z_]*_DEBUG' examples/*/platformio.ini` should print nothing.

## Why builds are staged outside the library tree

`ota_build.py` never builds in place. Each build gets a staging project under `--stage`, holding
symlinks to the example's files, the secrets file, and a sibling `<example>.lib/` with a pruned
copy of the library (`src/`, `library.json`, `library.properties`, `keywords.txt` only). Each of
these was found the hard way:

- **A library symlinked inside the example is a cycle** (the examples live inside the library);
  PlatformIO's dependency finder never terminates.
- **The library must be in `lib_dir`**, not `lib_extra_dirs`, or its own dependencies are never
  installed.
- **Only a pruned library**: linking the repo root exposes other examples' `.pio/libdeps` as
  libraries, and an ESP8266 build picked up an ESP32 one.
- **`lib_dir` outside the staged project**: examples use `src_dir = .`, so a `lib/` inside is also
  compiled as project source - twice. ESP32 fails to link; ESP8266 links silently. So a green
  ESP8266 build proves nothing here; check staging changes on ESP32.
- **Building in place leaves `<sketch>.ino.cpp`** in the example, which hides it from the Arduino
  IDE's Examples menu.
- **Two cache traps.** The secrets file's content is part of PlatformIO's project checksum, so it is
  written only when it differs, or every run rebuilds from scratch. A symlinked library is not part
  of it, so `--lib local` and `--lib registry` need separate staging trees, or a "registry" build
  is silently your working tree.
- **`extra_configs` globs resolve against the current directory**, not the `.ini`'s. `pio run -d`
  changes directory itself; `ota_keys.py` does too before parsing an example, or it would read the
  demo's own `platformio-local.ini`.

## Runbook

Everything runs from the demo directory: `cd ~/Documents/Arduino/frugal-iot-demo`.

**1. Commit the library.** `--lib local` (the default) refuses a dirty tree without `--force`,
because a binary from uncommitted work cannot be reproduced. `--force` is fine while iterating;
build the fleet from a clean tree, so `build.json` records a real git sha.

**2. Refresh the key table.**

```
./scripts/ota_keys.py --org dev -o ota_keys.tsv
```

Prompts for the password; the session is cached in a `0600` cookie jar shared with the upload. It
joins each node's live `ota/key` (`/config.json`), its enrolment state (`/nodes_list/:org`), the
example map and the aliases. Run it again after any change to `ota_aliases.tsv`. Orphans - keys on
the server that no node runs and no example builds - are reported, never deleted.

**3. Edit the table.** It is a TSV; change the `build` column.
- A key no example builds is usually a rename: add an alias and go back to step 2.
- A node that needs its own firmware: `build=y`, its id in `target_node`, and `example`/`env` by
  hand.
- Anything not rebuilt this round: `build=n`.

Preview with `--list`. One build can publish several keys (an alias, a pinned node).

```
./lib/Frugal-IoT/scripts/ota_build.py --manifest ota_keys.tsv --list --stage ./ota-stage
```

**4. Build.**

```
rm -rf ota-stage        # only when starting a round cleanly
./lib/Frugal-IoT/scripts/ota_build.py --manifest ota_keys.tsv \
    --secrets platformio-secrets-local.ini --stage ./ota-stage
```

Never leave out `--secrets`: the binary would carry no enrolment secret, so a node could not
re-enrol after a factory reset. Each build is silent for a minute or two (`--verbose` streams it).
It stops at the first failure, keeping what is built.

**5. When a build fails.** Usually an example calling library code that only exists under a
`*_DEBUG` flag. Fix it, then carry on with `--skip-built --force`, which skips what is already
built rather than rebuilding everything after each library edit. When all compile, run once more
**without** `--skip-built`, so everything is built against the final library. Every run lists
staged binaries whose library fingerprint differs from the library on disk.

**6. Check the staging tree.**

```
./scripts/ota_upload.py --check --stage ./ota-stage
```

Local only. Want: one fingerprint line, every binary with an enrolment secret, none dirty.

**7. Upload.**

```
./scripts/ota_upload.py --org dev --stage ./ota-stage --dry-run   # always first
./scripts/ota_upload.py --org dev --stage ./ota-stage
```

Each binary goes to `<org>/<project>/<otakey>/` or, when pinned, `<org>/<project>/<nodeid>/`, as
its `build.json` says. `--project` defaults to `+`. `--skip-unchanged` skips binaries identical to
what is published; uploading one again is harmless anyway, as nodes compare md5. It refuses a
binary with no enrolment secret, a tree with more than one library fingerprint, and a dirty build;
`--force` overrides all three.

**8. Afterwards.** Re-run step 2 now and then: when no node reports an aliased old key, delete its
line from `ota_aliases.tsv`.

## Server details the scripts rely on

- `POST /login` is a form login. Success and failure are both a 302, so check the `Location`
  header, not the status.
- `POST /ota_update` is multipart with `organization`, `project`, `otakey` **before** `file`: the
  server reads only fields that arrive ahead of the file, and checks permission while storing it.
- `GET /ota_list/:org` lists published keys; `GET /ota_get/:org/*path` downloads one.
