# XPLAY OS two-app architecture

## Package roles

- XPLAY OS Frontend (apps/xplay-frontend): separate UWP package; owns the visual shell, JSON catalog import, navigation and launch requests.
- XPLAY Executor: the existing Tiramisu UWP host package (package/AppxManifest.xml, src/host/main.cpp); owns game discovery, runtime setup, PE loading and execution.
- Shared contract (shared/protocol/game-launch.schema.json): stable JSON shape for catalog/launch metadata.

## Launch flow

1. Frontend imports a catalog JSON selected by the user.
2. The player selects a game and chooses Play.
3. Frontend activates xplayexec://launch?game=<url-encoded-name>.
4. Executor validates the requested game against its own discovered library before queuing its existing launch funnel.
5. A return protocol can later report structured launch status.

## Integration gates still required

- Register xplayexec in the Executor package manifest.
- Handle ProtocolActivatedEventArgs in the Tiramisu host and validate the game name before setting g_pending_launch.
- Build the frontend package with the Windows UWP toolchain and include required visual assets.
- Produce a separately installable MSIX for each app.
- Verify both packages install together on Xbox Dev Mode.
- Test URI activation, JSON import, controller focus and a legally owned/homebrew test title on hardware.

## Platform boundary

The Executor launches only games it can discover and access through its own permitted storage locations. A URI is a selection request, not a way to bypass package isolation, DRM, ownership checks or UWP capabilities.
