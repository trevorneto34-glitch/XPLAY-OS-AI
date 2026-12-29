# XPLAY OS JSON and Hydra download sources

XPLAY OS accepts public source URLs that return the official Hydra download-source JSON structure. The user adds the source URL; XPLAY OS stores it, refreshes it on request, and displays each game's advertised URI. A source is metadata plus one or more download URIs; it is not proof of ownership or compatibility.

## Hydra format

```json
{
  "name": "My backups",
  "downloads": [
    {
      "title": "Game Title",
      "fileSize": "6.98 GB",
      "uris": ["https://example.org/my-owned-game.zip"],
      "uploadDate": "2026-11-12T00:00:00.000Z"
    }
  ]
}
```

The dashboard source manager reads `name`, `downloads[]`, `title`, `fileSize`, `uris[]`, and `uploadDate`. Each download entry becomes a catalog card. URL sources can be refreshed individually or together, and removed from the list. The LAN companion portal on port `9127` now accepts a local `.json` file or an HTTP(S) source URL (16 MB maximum); URL fetching is performed by the Xbox host, so browser CORS restrictions do not apply. The submitted catalog is validated by the native Xbox JSON parser, previewed in the JSON tab, and cached as the last valid catalog in LocalState. The native JSON tab itself still previews entries only and does not yet turn catalog metadata into installed-game records or launchable games.

## Portal JSON import API

- `POST /api/json-catalog` accepts the raw contents of a `.json` file.
- `POST /api/json-catalog-url` accepts an HTTP(S) URL as its request body; the Xbox host fetches the JSON source.
- Both endpoints enforce a 16 MB limit and hand the received catalog to the native JSON validator.

## Download integration

The Xbox host already exposes `POST /api/download-url` and `GET /api/status`. XPLAY OS uses these endpoints to request a download on the console and display the host's download progress. The native downloader stages the file, checks the transfer length, and for ZIP files extracts and verifies that a Windows executable or supported disc image exists before publishing it to the local games folder.

For safety and compatibility, the dashboard only offers integrated download for direct HTTP(S) file URLs ending in `.zip`, `.iso`, `.img`, or `.bin`. Magnet links, torrent links, and web pages for third-party file hosts are not direct file downloads and are not passed to the native downloader. The user must have the right to download the file. This does not bypass store licensing or guarantee that Tiramisu can run the game.

## Simple catalog format

A top-level array or an object containing `games`, `catalog`, or `items` is also accepted:

```json
{
  "name": "My catalog",
  "games": [
    {
      "id": "sample-game",
      "title": "Sample Game",
      "description": "Optional description",
      "cover": "https://example.org/cover.jpg",
      "downloadUrl": "https://example.org/owned-game.zip",
      "executable": "Game.exe",
      "architecture": "x64",
      "size": "2.4 GB"
    }
  ]
}
```

## Notes

- Dashboard URL import and refresh use browser `fetch`; the remote source must permit CORS. If it does not, a native Xbox-side source proxy is still needed.
- Dashboard source URLs and cached catalog data are saved in browser storage; the native app separately caches its last validated local JSON file in LocalState.
- The native JSON tab currently previews catalog entries only. It does not yet turn those entries into installed-game records or launchable games.
- Adding a catalog item to the library adds metadata only. It is not marked installed until the native host detects the files.
- Each URI is shown as an option. The current native URL downloader is Xbox-UWP-only and only accepts direct HTTP(S) ZIP/ISO/IMG/BIN URLs; magnet links, torrent protocols, and host landing pages require additional downloader integrations.
- Dashboard preview builds cannot download to an Xbox unless served by the running XPLAY host.
