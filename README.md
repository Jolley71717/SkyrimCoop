# SkyrimCoop

**Alpha: for testers.** The builds are for people who want to try it and report what breaks. Expect bugs, and back up your saves before every session.

SkyrimCoop will be a co-op mod for The Elder Scrolls V: Skyrim Special Edition on Steam, from the makers of [F4Multiplayer](https://github.com/Jolley71717/F4Multiplayer), the co-op mod for Fallout 4. The idea is the same one:

- **Join through Steam.** The host invites friends from the Steam overlay. No server to set up, no ports to open.
- **The host's world is the world.** One player hosts from their own save; friends play in it with their own characters.
- **Quests are shared.** What the group does counts for the group, not only for the player who started it.
- **Different mods are fine.** You don't need the same mod list or load order. What comes from a mod your friend doesn't have is left out of their game, so the same list still works best for mods that add things.
- **Bring your friends.** Press F8 (or pick "Bring friends to me" in the F1 menu) and every friend who is free comes to you; anyone busy says why. New, not yet tried in a game.
- **Tested before each release.** One game plays the release candidate with scripted friends for 30 minutes before it becomes a release.

## Where it is today

SkyrimCoop is an alpha: the newest version is 0.10.0, and it still has bugs. It is an SKSE plugin for Skyrim Special Edition on Steam, made and tested on 1.7.104, for two players over Steam (up to 4 by default in the settings; more than two is untested). The main features were also tried on 1.5.97, 1.6.640 and 1.6.1170, in 0.5.2, and one side in the civil war, the masks, house chests and horses in 0.6.0; what is new since 0.7.0 was tried on 1.7.104 alone. Every other version from 1.6.317 is experimental: the mod loads, but nobody has tested it there. What a release can and cannot do is in its release notes on the [releases page](https://github.com/Jolley71717/SkyrimCoop/releases); [dist/INSTALL.md](dist/INSTALL.md) says how to install it.

Before you install it, you also need the **latest Microsoft Visual C++ v14 Redistributable (X64)**, from [Microsoft's own page](https://learn.microsoft.com/en-us/cpp/windows/latest-supported-vc-redist). Many PCs already have it.

[docs/ROADMAP.md](docs/ROADMAP.md) lists every feature: released, coming next and wanted, with the Skyrim versions that work.

[docs/PLAN.md](docs/PLAN.md) lists the phases in order, from "the plugin loads" to shared quests, and what each one has to prove before the next begins. There are no dates.

## Tracker

Every planned feature and known bug, and how far along each one is. Click the picture for the full tracker, with a page for each item.

<a href="https://jolley71717.github.io/SkyrimCoop/">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="https://jolley71717.github.io/SkyrimCoop/tracker-dark.svg">
    <img alt="Progress: how many items are at each step from queued to shipped" src="https://jolley71717.github.io/SkyrimCoop/tracker-light.svg" width="840">
  </picture>
</a>

Found a bug or have an idea? Use the [bug form](https://github.com/Jolley71717/SkyrimCoop/issues/new/choose) on GitHub.

## For the curious

- [docs/DESIGN.md](docs/DESIGN.md): how it is meant to work, and the decisions made so far.
- [docs/PROTOCOL-049.md](docs/PROTOCOL-049.md): the numbers protocol 49 takes: messages, records of the co-save, room for hooks.
- [docs/PORTING.md](docs/PORTING.md): what comes over from F4Multiplayer and what has to be written again for Skyrim.
- [docs/GETTING-STARTED.md](docs/GETTING-STARTED.md): setting up a game to develop against.
- [CONTRIBUTING.md](CONTRIBUTING.md): building, testing and sending a change.

## Credits

- **DwemerEngineer** wrote [GOG and 1.7 Memory Leak Fix](https://www.nexusmods.com/skyrimspecialedition/mods/169302) ([source](https://github.com/DwemerEngineer/GOG-Leak-Fix), GPL-3.0). SkyrimCoop's fix for the game's graphics memory leak is built on it ([docs/TEXTURE-LEAK.md](docs/TEXTURE-LEAK.md)).

## Supporters

This project is free and always will be. If you'd like to help keep it going, you can sponsor it on [GitHub Sponsors](https://github.com/sponsors/Jolley71717) or donate through [PayPal](https://www.paypal.com/donate/?hosted_button_id=BY3XE6ENUHJLG). Thank you.

Sponsors at $3 a month or more can have their name listed here.

No one yet. Yours could be the first name here.

## License

GPL-3.0-or-later, with the modding and linking exceptions in [EXCEPTIONS](EXCEPTIONS). See [LICENSE](LICENSE).

SkyrimCoop is a fan project. It is not affiliated with or endorsed by Bethesda Softworks, ZeniMax Media or Valve. The Elder Scrolls and Skyrim are trademarks of their owners.
