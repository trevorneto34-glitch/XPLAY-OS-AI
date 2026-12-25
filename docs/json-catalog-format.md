# XPLAY OS JSON catalog format

A JSON source is a catalog of game metadata. It is not an installer and it does not make a game executable by itself.

The importer accepts either a top-level array:

```json
[
  {
    "id": "sample-game",
    "title": "Sample Game",
    "description": "Optional description",
    "cover": "https://example.org/cover.jpg",
    "downloadUrl": "https://example.org/owned-game-archive.zip",
    "executable": "Game.exe",
    "architecture": "x64",
    "size": "2.4 GB"
  }
]
```

Or an object containing a `games`, `catalog`, or `items` array:

```json
{
  "name": "My catalog",
  "version": 1,
  "games": [
    {
      "name": "Another Game",
      "image": "https://example.org/another-cover.jpg",
      "download": "https://example.org/another-game.zip",
      "exe": "bin/AnotherGame.exe",
      "arch": "x64",
      "fileSize": "850 MB"
    }
  ]
}
```

## Recognized fields

- Name: `title`, `name`, or `game` (required).
- Identifier: `id` or `slug` (otherwise generated from the title).
- Description: `description` or `summary`.
- Cover: `cover`, `coverUrl`, `image`, or `poster`.
- Download page/file: `downloadUrl`, `download`, or `url`.
- Executable relative path: `executable`, `exe`, or `launch`.
- Architecture: `architecture`, `arch`, or `platform` (`x64` / `x86`).
- Size: `sizeBytes`, `size`, or `fileSize` (numeric bytes, or strings such as `2.4 GB` and `850 MB`).

Only HTTP(S) cover and download links are retained. URL import requires the remote server to permit browser CORS requests. Local JSON files up to 5 MB are supported. Imported sources are saved in browser storage.

Adding an entry to the XPLAY OS library adds its catalog metadata only. The game remains uninstalled until its files are actually present and verified. The current importer does not silently download, extract, install, bypass store licensing, or guarantee that the executable is compatible with Tiramisu.
