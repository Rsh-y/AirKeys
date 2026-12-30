# Interactive website demo

The website embeds this standalone, browser-only preview. It shares the controller's
trackpad, joystick, key-cap and presentation-timer components and styles. The
remaining demo controls use local state and do not send input to a computer or board.

After changing the shared controls, styles or demo, build the static files from
the web directory:

    npm ci
    npm run build:demo

The build writes only to `docs/demo/`. Commit those generated files alongside
the source changes so GitHub Pages can serve the preview.
