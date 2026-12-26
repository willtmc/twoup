# TwoUp

Read web articles and your [Readwise Reader](https://readwise.io/read) queue on Omarchy as a two-page book spread.

Built with C++ and Qt Quick, TwoUp follows the active Omarchy theme, Hyprland window rounding, and desktop language live, stores your Readwise token in the desktop keyring (`libsecret`), and renders articles two pages at a time using Mozilla's Readability.

## Build & install

```bash
./bin/build
./bin/test
cmake --install build --prefix ~/.local
```

Launch **TwoUp** from the Omarchy app launcher (`Super + Space`), or pass a URL directly:

```bash
twoup https://example.com/article
```

## Readwise Reader

Paste an access token from [readwise.io/access_token](https://readwise.io/access_token) on the start screen. TwoUp stores it in your desktop keyring and loads:

- **Inbox**, **Later**, **Shortlist** — full paginated queues with Newest (`N`), Oldest (`O`), Alternate (`X`), and Random (`S`) quick picks.
- **Feed** — unseen RSS and newsletter items from the last 14 days (cached locally and updated incrementally via `updatedAfter`). Pressing `A` / **Mark as read** marks Feed items seen (`seen: true`, `reading_progress: 1`) without moving them into your Library Archive, and pressing `S` / **Save to Later** moves keepers into **Later**.

## Keyboard shortcuts

| Key | Action |
|---|---|
| `N` / `O` | Read newest or oldest save in the queue |
| `X` / `S` | Alternate ends or pick a random item from the queue |
| `↑` `↓` / `J` `K`, `Return` | Move through the queue and open the selected item |
| `R` | Refresh the current queue |
| `→` `Space` / `←` `⇧Space` | Next or previous spread (or click right/left half) |
| `Home` / `End` | First or last spread |
| `+` / `−` / `0` (or `Ctrl` + `+`/`−`/`0`) | Adjust or reset text size |
| `T` / `F` | Cycle reading theme (Omarchy, Paper, Sepia, Dark) or toggle serif/sans |
| `O` | Open the original article in your browser |
| `A` | Archive (or mark Feed item seen); on the last spread, also mark as read |
| `S` | Save a Feed item to Later |
| `Ctrl+L` | Focus the URL bar |
| `Esc` / `Ctrl+[` | Close shortcuts, cancel loading, or return to the queue |
| `F11` / `Ctrl+Shift+F` | Toggle full screen |
| `?` | Show or hide keyboard shortcuts |
| `Q` / `Ctrl+Q` | Quit |

## Credits

- [Readability](https://github.com/mozilla/readability) by Mozilla (Apache License 2.0), bundled in `src/Readability.js`.

## License

MIT. See [LICENSE](LICENSE).
