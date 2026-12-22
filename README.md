# Game-Key Card Placeholder Installer

Registers an inserted game-key card's real Application key as a HOME menu placeholder so a cart-aware Local Update Tool can receive its update. The blank icon is expected; no base-game content is installed. Tested with Pokopia.

## How it works

On a real ~~boy~~ Gamecard, when it gets inserted, NS gets a `PushApplicationRecord` call to register it. NS gets an application record ('key') for it referencing content (aka game data/NCA) and Control data/NCA (icons, app name, etc), and other content that Codex claims exists (It can't prove it real, I don't trust it). Once this is done, you can match local version as it now has a home menu entry, icon, name, basically a cache of that Control data. 

On a ~~pinnochio~~ game key cards, you insert it and there is just a stub Control data NCA. It has no icons, has no app name, nothing. Instead of making an NS record, it bitches at you as the billion dollar company didn't want to shell out for 16GB of NAND space for a game cart you paid 9001 USD for. The local update tool could not use the entry as an installed title. I tested directly with a change to Local Update Tool to use a game cart directly, it don't work, NS complains as there's no record.

This installer bypasses Home menu and does a `PushApplicationRecord` with the game cart info anyway with the application ID:

```
PushApplicationRecord(
  event = GameCardInserted (3),
  application_id = 0400A3A01EE4C000,
  content_references = [{
    key: {
      id = 0400A3A01EE4C000,
      version = 0,
      type = Application (0x80),
      install_type = 0
    },
    storage = GameCard (2)
  }]
)
```

And NS is a champ and just takes it, even knowing it reads the gamecard and doesn't find the rest of the data it expects (name, icons) it still installs a home menu entry for us. Just like an entry we could hit + on and do "Match Version with Local Users" with! But it has no icon, has no clue what its name is, it doesn't have any NCA data actually installed (including metadata) as all of that is stubbed out. The "control" metadata (control.nacp) doesn't even match up with the control content: It doesn't have a correct size for the data it describes, NS would likely refuse to let us install it anyway. But installing technically invalid content to the switch? That's scary, you can try it if you want but I ain't gonna brick my switch 2 to find out. Luckily we can get around that anyway, we're halfway there!

Now we have a home menu icon, we can just use https://github.com/AlexTech01/local-update-tool right? Not quite yet. If we try to call `nsGetApplicationDeliveryInfo` which succeeds, and we call `nsGetApplicationControlData2` to fill a buffer in memory with control.nacp. That fails though, we don't have a control.nacp! And that's required, oh no!

In comes a fork: After the above failure, it initiates the update room using the installed data but forget about `nsGetApplicationControlData2`, we just do it ourself: We read the *cartridge's* control.nacp into memory directly. The switch system lets the room get created, and away we go like the original local-update-tool does.

Now for the simple part: It transfers the entire game through this? Woah that's crazy, why does that work with a whole base game? The answer is that the entire game *is* an update install. Base [v0] is just a blank game, I realized this when I dumped my own Pokopia copy and "base" was just an empty exefs/romfs, and the entire game was in the "updates" folder.  The update contains all the legit metadata, all the files, everything, and after install even without kaihen loaded the game key cart starts up.

It's likely that other game key carts work the same way, at least in my opinion. Codex disagrees as that's unproven, but that's for the future to tell us more!


## Using it

If you do not have a digital game available for hbmenu override while the game-key card is inserted, an experimental option is to use [SeedSwap](https://github.com/Hinoaaaaaf212/SeedSwap) to install a Switch 1 title you own to the HOME menu. With kaiHEN running, hold **R** while launching that title to open hbmenu, then run this installer. This is a workaround until kaiHEN supports Album override; follow SeedSwap's own installation instructions.

**Y** refreshes the card, **Left/Right** selects an Application ID when the card reports more than one, and **+** exits. The app lists up to 16 IDs and lets you create a placeholder for the selected one. It refuses to overwrite an existing HOME menu entry or proceed when NS says game data is already installed.

Hold **ZR+X** to undo only while the matching card is inserted, this app's SD safety file still matches, the entry still has exactly the original GameCard reference, and no game entity has been installed. Once an update changes that entry, this Undo path stops rather than removing installed content. You can also remove the game through **System Settings > Data Management > Quick Delete/Manage Software**.

Use the [game-key-card fork of Local Update Tool](https://github.com/Kupie/local-update-tool) alongside this installer. The original Local Update Tool cannot open a room for the blank placeholder: its NS delivery and Control lookups fail. The fork adds an **[Inserted Cart]** entry, treats missing local delivery data as an empty version, and reads the card's NACP directly.

1. Download [the latest release](https://github.com/Kupie/game-key-card-placeholder-installer/releases/latest) and copy `game-key-card-placeholder-installer.nro` to `/switch/game-key-card-placeholder-installer/` on the modded Switch 2, then insert the game-key card and launch the homebrew.
2. Check the title ID it shows. Use **Left/Right** to select the intended ID if the card reports multiple applications. Hold **ZR+A** to add that ID's HOME menu entry. The app warns about the blank icon before it writes anything.
3. Download [the latest game-key-card fork of Local Update Tool](https://github.com/Kupie/local-update-tool/releases/latest) and copy `local-update-tool.nro` to `/switch/local-update-tool/local-update-tool.nro` on the modded console. Open it, press **Y** to refresh if needed, select the matching **[Inserted Cart]** entry (shown as **[Inserted Cart N/M]** for multiple applications), and press **A** to open the room. If the title also appears as a regular NS entry, choose the card entry.
4. On the donor console, select the same game, press **+**, then choose **Software Update → Match Version With Local Users** and join the room.
5. On the modded console, press **A** to receive and install the matching Patch. Keep the card inserted while testing and playing the game. The fork writes its log to `/switch/local-update-tool/diagnostics.log`.

The homebrew keeps its log at `/switch/game-key-card-placeholder-installer/diagnostics.log` and the safety file at `/switch/game-key-card-placeholder-installer/<titleID>.created.txt`. If something fails, the log includes the NS/NCM result for each step.

## Building it

This is a standalone repo. Install ounce-devkit plus `switch-freetype`, `switch-harfbuzz`, `switch-libpng`, `switch-bzip2`, and `switch-zlib`, then run `make` in a devkitPro shell. The output is `game-key-card-placeholder-installer.nro`, with this repo's `icon.jpg`, author **Kupie**, and version **0.2a** embedded in the homebrew metadata. The icon should be a 256×256 baseline JPEG.

The GUI loads the console's shared fonts through `pl:u` and FreeType. It mounts the inserted card's Control NCA to read `control.nacp` directly, which lets it show the title even before NS has cached it. `source/main.c` has the NS record and undo calls; `source/title_name.c` handles the NACP title formats; `source/unicode_canvas.c` draws the UI.

The project is MIT licensed under [Kupie's notice](LICENSE); the title parser retains its upstream MIT notice in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
