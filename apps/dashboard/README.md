# XPLAY OS dashboard preview

This is a standalone visual preview of the XPLAY OS controller-first dashboard.
It uses sample data in the browser and is not connected to the live Xbox host;
actions in this preview only change local sample state.

The production Xbox Dev Mode application is the native XPLAY OS host under
`src/host`. The Tiramisu-derived runtime remains an internal compatibility
engine and is not the product's visual identity.

Run the preview locally with Node.js 22.12 or newer.

    npm ci
    npm run dev

Run the type, logic, and production build checks.

    npm run lint
    npm test
    npm run build
