# RetroAchievements

Nebula can earn the achievements of the original Wii game on [retroachievements.org](https://retroachievements.org/). It is off until you turn it on under Settings, General, Achievements. Nebula's own achievements and mod achievements work the same whether it is on or off.

## Casual mode only

RetroAchievements lets ports of a game use the original game's set in casual mode. Nebula always runs in casual mode. Hardcore mode cannot be turned on.

Not every achievement of the set can be tracked. Nebula is a native program, so it has to rebuild the parts of the Wii's memory that the set reads, and only some of them are rebuilt. The settings screen shows how many achievements can be tracked. The others do not unlock. In this version the player's health, power-up and position, the comets, the timers and the play time are not rebuilt.

## Signing in

- **Password.** Type your user name and password in the game. The password goes to retroachievements.org once, over HTTPS, and is then overwritten in memory. It is never written to disk or to a log.
- **Token.** Type your user name and a sign-in token you already have.
- **Phone.** The game shows a QR code. A phone on the same network opens a small page that the game itself serves, and you type your user name and password there.

### What the phone page protects

The page is plain HTTP, because a game on your network has no certificate a phone would trust. The code holds a random key in the part of the address a browser never sends over the network. The page encrypts your name and password with that key before it sends them. Someone who only listens on the network cannot read them. Someone who can change pages on the network could replace the page and read what you type, so use it on a network you trust.

A code works once, for two minutes. The page answers only devices with a private network address, and it closes with the screen that shows the code.

## What is sent

Only to retroachievements.org, and only while RetroAchievements is on and you are signing in or signed in:

- your user name, and your password once or your sign-in token;
- a hash of your game disc, which tells the site which game it is;
- the achievements you unlock, and for an unlock sent later, how long ago it happened;
- what rcheevos, the RetroAchievements client library, sends during play, such as that a session is running;
- the program's name, version and operating system (`Nebula/2.1.0 (Windows)`).

The site shows that you are playing in Nebula. It is not told where you are in the game. Test runs, benchmarks and the check at start never connect.

## What is stored on your device

In the folder `settings/retroachievements`:

- your user name and sign-in token. On Windows the token is protected with your Windows account. Elsewhere the folder can be read only by your user;
- unlocks that were not sent yet, up to 512;
- the last achievement list of the game, so that a start without a network still works.

**Sign out** removes the user name and token. If unlocks are waiting, it asks whether to keep them for the next sign-in or delete them.

## The disc's hash

The import works the hash out from your disc image and keeps it beside `game.pak` as `game.pak.rahash`. A game imported by an older version has no such file. For the European and Japanese releases Nebula then uses the hash of the known disc. For the American release, import the game again. A game imported from an extracted folder has no hash. A disc image that was changed or re-packed may have a hash that the site does not know.
