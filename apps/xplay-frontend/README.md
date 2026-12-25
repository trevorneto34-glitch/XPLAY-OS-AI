# XPLAY OS Frontend (UWP)

Separate Xbox UWP package for the XPLAY OS library and controller-first shell.

- Imports a user-provided JSON catalog.
- Displays imported game entries.
- Sends a launch request to the xplayexec URI scheme.
- Does not download, unlock, or bypass game licenses.

The protocol handler must be registered by the Tiramisu Executor package before the launch button can work. See docs/two-app-architecture.md.