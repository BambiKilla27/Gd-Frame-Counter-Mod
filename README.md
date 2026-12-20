# Frame Counter (Geode mod for GD 2.2081)

Puts a tick / frame / time / death-tick counter on screen while you play.
Targets **Geode v5.11.2**, the last Geode release for GD 2.2081. Geode v6 is for 2.2091, so don't build this with v6.

## Easiest way to build: GitHub Actions (nothing to install)

1. Make a new GitHub repository (it can be private).
2. Upload everything in this folder, including the hidden `.github` folder. Using GitHub Desktop or
   `git push` is easiest, because the web uploader can skip hidden folders.
3. Open the **Actions** tab. The "Build Frame Counter" workflow runs on every push, and you can also start it with "Run workflow".
4. When it finishes (about 5–10 min), download the **Frame Counter** artifact. It's a zip with a `.geode` file inside.
5. Put the `.geode` file in `Geometry Dash/geode/mods/` and restart GD.

## Building locally (Windows)

1. Install Visual Studio 2022 (or the Build Tools) with the "Desktop development with C++" workload, plus CMake.
2. Install the [Geode CLI](https://docs.geode-sdk.org/getting-started/geode-cli) and run `geode sdk install`.
3. Point the SDK at the 2.2081 release: `geode sdk update v5.11.2`, then run `geode sdk install-binaries`.
4. In this folder, run `geode build`. The CLI installs the finished mod into GD for you.

## Settings

Go to Geode → Frame Counter → Settings. You can also change them from the pause menu mid-level, and they apply within half a second.

| Setting | What it does |
|---|---|
| Show Tick | Physics tick (`GJGameState::m_currentProgress`, 240/s). Same number macro bots use, and it rewinds on practice checkpoints |
| Show Rendered Frames | Frames drawn since the attempt or respawn started (depends on FPS) |
| Show Time | `m_levelTime`, in seconds |
| Show Death Tick | Tick of your most recent death. Stays visible after respawning |
| Practice Mode Only | Hide the counter outside practice |
| Position / Single Line / Font / Scale / Opacity / Text Color | Appearance |

## Notes

- Works next to Mega Hack. With Mega Hack noclip on you don't actually die, so the death tick won't update.
- To support Android or Mac too, add `"android": "2.2081"` / `"mac": "2.2081"` under `gd` in `mod.json` and add those
  targets to the workflow (see geode-sdk/build-geode-mod's `examples/multi-platform.yml`).
