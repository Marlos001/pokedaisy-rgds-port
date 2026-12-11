# Installing the upstream-sync build on the RG DS Plus

Built from branch `upstream-sync-2026-12` (port `0e45bc4`, upstream PokeDaisy `v1.7.1-beta.3`),
aarch64, Debian 12 cross compiler, linked against the device's own SDL 2.32.10.

| File here | Goes to on the handheld | Notes |
|---|---|---|
| `pokedaisy` | `/data/home/pokedaisy-unbound/pokedaisy` | Replaces the current binary (back it up first, below). |
| `pokedaisy-legacy` | `/data/home/pokedaisy-unbound/pokedaisy-legacy` | Optional: the old port host (PRs #2, #3, #4 merged), as a fallback. |
| `NOTICE`, `NOTICE.upstream`, `LICENSE` | `/data/home/pokedaisy-unbound/` | Replace `NOTICE` and `LICENSE`; `NOTICE.upstream` is new. |

Unchanged: `run-gba`, `supported.sha1` (all six ROMs on the device are already listed), `saves/`,
`/data/banana/systems.conf`.

## Steps (from this folder, on the PC)

```sh
H='ssh -o BatchMode=yes -o HostName=192.168.15.3 banana'
D=/data/home/pokedaisy-unbound

# 1. Back up the current binary and the saves on the handheld
$H "cd $D && cp -p pokedaisy pokedaisy-before-upstream-sync && cp -rp saves saves-before-upstream-sync"

# 2. Copy the new files (no scp on the device: cat over ssh), then check the hashes
$H "cat > $D/pokedaisy.new"         < pokedaisy
$H "cat > $D/pokedaisy-legacy.new"  < pokedaisy-legacy
$H "cat > $D/NOTICE.upstream"       < NOTICE.upstream
$H "cat > $D/NOTICE"                < NOTICE
$H "cat > $D/LICENSE"               < LICENSE
sha256sum pokedaisy pokedaisy-legacy
$H "cd $D && sha256sum pokedaisy.new pokedaisy-legacy.new"   # must match the line above

# 3. Put them in place
$H "cd $D && chmod 755 pokedaisy.new pokedaisy-legacy.new && mv pokedaisy.new pokedaisy && mv pokedaisy-legacy.new pokedaisy-legacy"
```

Expected sha256:

- `pokedaisy` bc33e889e20e5e7f4b015a2e626d6e2b2df80309e55a5747f4f61d34942b5e6c
- `pokedaisy-legacy` 729502ac2c2f140de47574176ba1f4071a641932d06f482649492c88bc74616e

Then launch a GBA game from BananaOS as usual (`run-gba` starts `./pokedaisy --xbox --layout stacked ...`).
The log is `$D/pokedaisy.log` (stdout) and `$D/pokedaisy-1.7.log`.

## What changes for the player

- Settings start fresh in `pokedaisy-1.7.ini` (screen STRETCH by default); the old `settings.ini` is left alone
  for `pokedaisy-legacy`.
- Saves are the same files (`saves/<rom name>.sav`, mGBA format); a timestamped copy goes to `backups/` at each
  start (last 10 kept). Save states are new (`states/<rom name>.mgba.ssN`).
- Buttons: A/B/L/R/Start/Select = GBA. X = companion focus. Y or L3 = QUICK MENU. L2 / R3 = previous / next
  companion tab. Hold R2 = fast forward. Hold X+Y for a second = quit to BananaOS.
- Bottom screen: upstream 1.7's companion (PARTY, DEX, MAP, BAG, CARD, BOXES, NUZLOCKE, guides).
- Recordkeepers: upstream reads it but has no battle-menu taps for it (PR #4's taps are only in
  `pokedaisy-legacy`). Azul Agua: party, bag, map and battle menus from PR #3's addresses; no Pokédex pages.

## Use the old host instead

```sh
$H "cd $D && sed -i 's|\./pokedaisy --xbox|./pokedaisy-legacy --xbox|' run-gba"
```

(Undo with the same `sed` the other way round.)

## Roll back

```sh
$H "cd $D && mv pokedaisy-before-upstream-sync pokedaisy"
```

The saves stay compatible both ways; `saves-before-upstream-sync/` holds the copy from step 1.
