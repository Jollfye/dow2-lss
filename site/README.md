# Public Website (`public/site/`)

Zero-backend static player showcase and lobby invite site deployed to GitHub Pages:

- `/` (`index.html`) → Warhammer 40k–styled Last Stand Solo player website (**LSS** & **LSSFS** downloads, screenshot showcase, 10-language switcher defaulting to English, Final Stand credits, Windows SmartScreen guide, Ko-fi/bug-report/author links, developer docs, and Allure link)
- `/join/lss/#<8hex>` → hands off to `dow2lss://join/<8hex>` (`LssLauncher.exe`)
- `/join/lssfs/#<8hex>` → hands off to `dow2lssfs://join/<8hex>` (`LssFsLauncher.exe`)
- `/allure/` → Live Allure 3 test report published by CI (preserved alongside `site/` in `publish-allure-pages`)

The `#<8hex>` URL fragment on `/join/*` is parsed exclusively in client-side JavaScript (`join/join.js`) and is never sent to any HTTP server. Both invite routes ship distinct static OpenGraph metadata so Discord, Telegram, and Steam Chat display accurate preview cards for **LSS** vs **LSSFS** with zero server code.

## Key Art

The site hero backdrop (`assets/hero_banner.jpg`, `1600x620`) and social card (`assets/og_card.jpg`, `1200x630`) — together with the repository banner (`../assets/shared/docs/hero_banner.png`, `1600x555`) — are cropped and Lanczos-3 downscaled from the uncropped `2048x1152` master [hero_banner_full.png](../assets/shared/docs/hero_banner_full.png).

## Local Preview (Single PC)

Serve `public/site` locally with Python's built-in HTTP server:

```powershell
python -m http.server 8080 --directory public/site
```

Then open in a desktop browser:

- Player website: `http://127.0.0.1:8080/`
- Language preview via query param: `http://127.0.0.1:8080/?lang=ru`
- LSS invite bounce: `http://127.0.0.1:8080/join/lss/#857f0565`
- LSSFS invite bounce: `http://127.0.0.1:8080/join/lssfs/#857f0565`
- Append `?noauto=1` (for example `http://127.0.0.1:8080/join/lss/?noauto=1#857f0565`) to preview invite pages without triggering the immediate URI launch on load.

## Temporary Cross-PC HTTPS Tunnel (Pre-Publication)

Before the public GitHub Pages site is live, expose the local static server over HTTPS to test the full Discord → browser → launcher → Steam/DOW2 flow across two PCs:

1. Start the local static server:
   ```powershell
   python -m http.server 8080 --directory public/site
   ```
2. Expose port `8080` over HTTPS with a temporary tunnel (for example `ngrok http 8080` or `cloudflared tunnel --url http://127.0.0.1:8080`).
3. On a **development-profile** host build, set the dev-only `LobbyInviteBaseUrl` override to the tunnel URL (`https://<tunnel-host>/join/lss` or `https://<tunnel-host>/join/lssfs`). Release builds pin `https://jollfye.github.io/dow2-lss/join/{lss,lssfs}` and ignore dev overrides.
4. Click the in-lobby **Share** button, send the resulting `https://...#<8hex>` link over Discord to PC #2, and verify PC #2 launches directly into the host's OPEN slot.

## GitHub Pages Deployment

The `.github/workflows/offline-ci.yml` `publish-allure-pages` job stages `public/site/` at the Pages root (`/`), copies the generated Allure 3 report into `/allure/`, preserves `history/history.jsonl` at `/allure/history/history.jsonl`, writes `.nojekyll`, and deploys cleanly without a `gh-pages` branch.
