# milkymcp — MilkyTracker MCP server

`milkymcp` is a [Model Context Protocol](https://modelcontextprotocol.io) server
that lets AI assistants (Claude Code, Claude Desktop, or any MCP client) create,
inspect, edit, save and render MilkyTracker songs (`.xm` / `.mod`) without the GUI.

It uses MilkyTracker's own module loader, XM/MOD writers and replay engine
(milkyplay), and keeps songs in the same in-memory layout as the tracker. A file
saved by `milkymcp` loads and plays in MilkyTracker exactly as written.

## Building

`milkymcp` is built by default with the rest of the project:

```sh
mkdir build && cd build
cmake ..
make milkymcp           # binary: build/src/tools/milkymcp/milkymcp
make check-milkymcp     # end-to-end test (needs python3)
```

Pass `-DMCP=OFF` to CMake to skip it. `make install` installs it next to
`milkytracker` and `milkycli`.

## Connecting a client

The server speaks MCP over stdio. It takes no arguments.

Claude Code:

```sh
claude mcp add milkytracker -- /path/to/milkymcp
```

Claude Desktop / generic `mcpServers` config:

```json
{
  "mcpServers": {
    "milkytracker": { "command": "/path/to/milkymcp" }
  }
}
```

Relative file paths in tool arguments are resolved against the server's working
directory. Use absolute paths if your client starts servers somewhere else.

## Model

The server holds **one song** in memory. Edits change only that copy; nothing is
written to disk until `song_save` (or `render_wav`, which writes a WAV file).

Numbering follows the tracker:

| Thing | Base | Notes |
|---|---|---|
| patterns, order positions, rows, channels | 0 | decimal in tool arguments |
| instruments | 1 | hex in pattern text (`0A` = 10) |
| samples within an instrument | 0 | 16 slots: 0–15 |

## Tools

| Tool | What it does |
|---|---|
| `song_new` | New empty XM song (channels, title, BPM, speed) |
| `song_open` | Load any format MilkyTracker reads (XM, MOD, S3M, IT, MTM, …); non-XM formats are converted to XM like the tracker does |
| `song_save` | Save as `.xm` or `.mod` (warns when MOD can't represent the song) |
| `song_info` | Title, channels, BPM/speed, order list, patterns, used instruments, estimated length |
| `song_set` | Change title, channels, BPM, speed, restart position, global volume, frequency table |
| `orders_set` | Replace the order list; referenced patterns that don't exist are created |
| `pattern_get` | Read a pattern (or a row/channel range) as a text grid or JSON |
| `pattern_write` | Write cells from a text block or a list of cell edits; validated before anything is written |
| `pattern_new` | New empty pattern or copy of an existing one, optionally appended to the order list |
| `pattern_resize` / `pattern_clear` / `pattern_transpose` | Change row count, erase a range, shift notes |
| `instrument_list` / `instrument_set` | List instruments and samples; rename an instrument, set its key map |
| `sample_load` | Load WAV / AIFF / IFF / raw audio into an instrument's sample slot |
| `sample_set` / `sample_clear` | Volume, panning, finetune, relative note, loop mode/range; delete a sample |
| `render_wav` | Render the song or an order range to WAV with the tracker's replay engine |
| `effects_reference` | Cheat sheet for the cell notation and FT2 effects |

Resources: `milkytracker://song/info`, `milkytracker://reference/effects`,
and the template `milkytracker://pattern/{index}`.

## Pattern text

`pattern_get` returns, and `pattern_write` accepts, FastTracker II style text:

```
Pattern 0 (64 rows), rows 0-3, channels 0-1
Row | Ch0           | Ch1           |
000 | C-4 01 40 ... | --- .. .. ... |
001 | --- .. .. ... | E-4 02 .. 304 |
002 | --- .. .. A04 | --- .. .. ... |
003 | === .. .. ... | --- .. .. ... |
```

Each cell is `NOTE INS VOL EFF`:

* **Note:** `C-4`, `F#3`, `Db5` (flats accepted), octaves 0–7; `===` / `OFF` = key off; `---` = none.
* **Instrument:** two hex digits `01`–`80`; `..` = none.
* **Volume column:** `00`–`40` hex sets the volume. Otherwise a symbol plus one hex digit:
  `-` slide down, `+` slide up, `d`/`u` fine slide down/up, `s` vibrato speed,
  `v` vibrato depth, `p` panning, `l`/`r` panning slide left/right, `m` tone portamento.
* **Effect:** FT2 effect letter plus two hex digits (`A0F`, `F06`, `E91`, `X12`, …); `...` = none.

When writing text:

* A leading decimal row number (`012 |`) picks the row. Without one, lines fill
  consecutive rows starting at `row_start`.
* Cells fill channels starting at `channel_start`.
* An empty segment between bars (`| |`) leaves that cell unchanged.
* Header lines copied from `pattern_get` output are ignored, so output can be
  edited and sent back as is.

## Limitations (current version)

* No live control of a running MilkyTracker instance (play, cursor, and so on).
  That is planned as a separate, optional build feature.
* Envelopes, auto-vibrato, XI instrument files, sample waveform editing and
  MilkySynth instruments can't be changed yet. They are kept when loading and saving.
* No undo: save often, or keep the original file.
