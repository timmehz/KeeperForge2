# The game's settings file (game_registry_file)

[reference: Flame registry_to_config] Dungeon Keeper 2 keeps its own settings (video, sound, keys, the player's name
and the rest) in the Windows registry. KeeperForge2 keeps them in `KeeperForge2\game-registry-config.yml` instead
(GameRegistry.cpp), on by default (`game_registry_file: on` in config.yml). [reading tested in game 2026-12-23: 101 values; saving a
changed setting not checked]

## What the game does [verified in the export]
- All its settings go through its own registry key wrapper. Its root (0x5620E0, thiscall (key, out, subkey, user))
  opens "Software\Bullfrog Productions Ltd" (0x6BD6C8) under the local machine (user 0) or the current user (user 1)
  with RegCreateKeyExA, then "Dungeon Keeper II" (0x6BCA0C) and its subkeys.
- The game calls six registry functions in all: RegCreateKeyExA, RegOpenKeyExA, RegOpenKeyA, RegQueryValueExA,
  RegSetValueExA and RegCloseKey. RegOpenKeyA is used after a failed value read, to tell a missing value from a key of
  that name (0xFFFFFFFE then).
- The only other registry read is the Windows version check (RegOpenKeyExA on the machine's
  "System\CurrentControlSet\Control..."), which is left to the registry.

## How KeeperForge2 answers it
- The game's import slots for the six functions point at ours. A key under the Bullfrog path, of the machine or the
  user, gets a handle of ours (a number from 0x6B460000 up, far above any real handle); everything else goes to the
  registry as before.
- Keys and values live in memory and in the file, by path: "Machine\..." for the local machine's part, "User\..." for
  the current user's. Names ignore case, as the registry's do. Reads follow the registry's rules (size asked for with
  no buffer, ERROR_MORE_DATA when the buffer is short, ERROR_FILE_NOT_FOUND for a missing value or key).
- Each change (a new key, a value that is different) rewrites the file: written whole to a new file that then takes
  the old one's place.
- The first time (no file), everything under the Bullfrog key of both parts is copied from the registry into the file,
  so nothing is lost. The registry itself is never changed. Deleting the file copies it again at the next start.
- A file that exists but cannot be read is never written over: the game uses the registry that time.

## The file
- One line a value: `<key>\<value name>: <type> <data>`. Types: `dword` (a number), `string` ("text"; `\"`, `\\` and
  `\xHH` for other characters), `binary` (hex bytes), `type <n>` (hex bytes) for any other kind.
- A key with nothing in it is a line `<key>\` of its own.
- Lines starting with `#` are comments; the header explains the format.

## Differences from Flame
- Flame names each value it knows as its own option in its toml config, with defaults, and handles the rest as raw
  bytes. Here every value is kept as it is, with no list of known values, so a value the game adds later needs nothing.
- Flame's GOG config replacement (`replace_gog_config`: patch.dll's Config.ini) is not needed: our renderer replaces
  patch.dll's display wrapper, and its settings are in config.yml.
