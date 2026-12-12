# Geometry Wars 2 PC Plus 2.0.1

This is an unofficial fan-made port, not affiliated with or endorsed by the game's makers or publishers, and **no game files are included**: you need your own Xbox Live Arcade package.

## Ironman

- **All six modes as one game.** Deadline, then King, Evolved, Pacifism, Waves and Sequence, back to back, with no Game Over in between. Your score is a running total, and your multiplier and bombs carry on into the next mode. Pause whenever you need a breather.
- **Bombs work all the way through,** even in King, Pacifism and Waves, which have none of their own. The rings on the HUD show how many you have.
- **Quitting doesn't count.** Only a run that reaches its end goes on the board.
- **Its own online leaderboard, with no limit.** Nobody knows yet how high an Ironman run can go, so the board takes any score as it is. As on every board, the top places show runs with a replay.
- Find it on the Master modes page (press RB or 3 on Single Player), in place of Waves.

## Fixes

- **Sequence replays stay in step.** Sequence waits for the music before each new level, and replays didn't record how long that took, so they drifted at the first level change. New Sequence replays now record it and play back exactly. Older Sequence replays still can't, and their badge says "(recorded before 2.0.1)".
- **The Master modes have their names back.** Since 1.1, the Master page's tiles and leaderboard titles had been showing the base modes' names (Master Deadline's board said "Deadline Leaderboard"). They now say Master Deadline, Master Evolved, Master Pacifism and Ironman.
- **Bomb rings in Master Deadline and Master Evolved,** so you can see the bombs you've earned.
- A replay whose recording runs out now ends through Game Over instead of stopping where it is, and the Pilot card holds for 4 seconds, then fades.

## Also

- **A shout-out on the launcher:** PewPew Live 2, hand-made by a friend of the server. Check it out on [Steam](https://store.steampowered.com/app/5493110/PewPew_Live_2/) or iPhone ([free, no ads](https://apps.apple.com/us/app/pewpew-live/id1556977519), [paid](https://apps.apple.com/us/app/pewpew-live-2/id6599859335)).

## Known issues

- **Keep PC Plus in a folder with a plain path.** If the folder's path has accented or non-Latin letters anywhere in it (for example a Windows user name like "José", or a Japanese folder name), the game can't read its settings or won't start at all. The 2.0.0 notes said a fix was planned for this release; we've decided not to change it, because moving the folder fixes it. Extract PC Plus somewhere like `C:\Games\GW2`.
- 2.0.0 can't play replays recorded on 2.0.1 (Sequence and Ironman replays): it says so instead of playing them.
- A Sequence practice level that ends with a score of 0 doesn't save a score, so it leaves no replay or XP.
- We couldn't test laptops, Intel graphics or Linux.

## Installing

1. Download **GeometryWarsRetroEvolved2-v2.0.1-windows-x64.zip**, extract it anywhere you can write to, and run `geometry_wars_retro_evolved_2.exe`. To update, extract it over your current folder or use the launcher's update.
2. On the **Play** page, click **Install from package...** and pick your Geometry Wars: Retro Evolved 2 package (Title ID `584108FF`, game version 0.0.1.2).
3. Press **PLAY**.

You need Windows 10 or 11 (64-bit), a DirectX 12 graphics card and the latest Microsoft Visual C++ 2015-2022 Redistributable (x64). The build isn't digitally signed, so SmartScreen may warn you: choose **More info**, then **Run anyway**.

## Files

| File | SHA-256 |
| --- | --- |
| `GeometryWarsRetroEvolved2-v2.0.1-windows-x64.zip` | `3177d863639d2c34aaa07fb83c3f3a5f0062ecc583f887416195acc8c6a506e8` |
