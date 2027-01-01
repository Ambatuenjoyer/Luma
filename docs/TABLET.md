# Luma on a tablet

An Android app for a tablet beside the PC. It can be the tablet's home screen. It shows the PC's load, the running game with its frame rate, what is playing, and activity with a week in short and a searchable timeline. Its buttons run commands of [Luma Core](CORE.md), and it can wake the PC and put it to sleep.

It needs Android 10 or later. It was made for a Galaxy Tab S4 in landscape. Phones are not laid out yet.

## Install and connect

1. On the tablet, open [Luma-Tablet.apk](https://github.com/Ambatuenjoyer/Luma/releases/download/nightly/Luma-Tablet.apk) and allow the browser to install it.
2. On the PC, open Luma's settings with the gear in the top bar, choose **Tablet and phone** and turn on network access.
3. Open the app. It finds the PC if both are in the same network, and the PC asks whether to allow it. Compare the number on both screens and press *Allow*.

That is needed once. Afterwards the tablet connects by itself, also after a restart of either. Without the question every device in your network could control the PC. *Use a code* is the other way, for a network where the tablet does not find the PC, or for a tablet that may run scripts.

To use it as the home screen, open Settings in the app, then *Choose the home screen*. **Apps** in the sidebar has the tablet's own apps, and Settings leads to Android's settings, where another home screen can be chosen again.

A newer version installs over the old one: Settings, *Get the newest version*. It updates by itself only if [Luma Server manages the tablet](#managed-by-luma-server) and that is switched on there. Home says when there is a newer one: the app asks GitHub for the newest build's number when it is opened and every six hours, and sends nothing about you. This needs the signing key described under [Security](#security).

## Waking the PC and putting it to sleep

The button is always at the bottom of the sidebar: *Sleep PC* while it is on, *Wake PC* while it is not. Sleep asks once more on the tablet and nothing on the PC. A tablet that was paired before this existed asks the PC for that right first.

The tablet sends a Wake-on-LAN packet into the home network. Nothing on the PC takes part, so it works while the PC sleeps or is off, if the PC allows it: switch on Wake-on-LAN in the BIOS and for the network card in Windows. `powercfg /devicequery wake_armed` lists what Windows lets wake it; a card that is missing there is added in the Device Manager, *Power Management*, *Allow this device to wake the computer*. After a full shutdown many PCs also need *fast startup* off. Wake-on-LAN over Wi-Fi often does not work. The PC tells its hardware address while connected, so the tablet has to have been connected once. If Luma Server is connected, the tablet asks it to send the packet too: it is usually wired, and some routers do not pass such packets on from Wi-Fi. That needs the server on the host's network, see its README.

Some network cards wake the PC for any connection attempt. So the tablet does not knock while the PC sleeps. It waits until the PC says by itself that it is awake.

Restart and shutdown are missing on purpose: Core asks for approval at the PC.

## Hotkeys

A button of the deck can press a key combination on the PC, for example the one that mutes Discord. Save it on the PC first, in Luma's settings under **Tablet and phone, Hotkeys**: type `Ctrl+Shift+M` and press Enter, then open it to give it a name. On the tablet it is in the list of the deck's editor. The tablet only names a saved hotkey, it cannot type.

The keys go to the program in front, as if pressed on the keyboard. Combinations that a program catches everywhere, such as Discord's, work from anywhere. Keys up to F24 are allowed, and F13 to F24 are on no usual keyboard, so nothing else uses them. Windows drops the keys while a program in front runs as administrator, and the tablet then says so. Some games ignore simulated keys, and Luma cannot see that. Ctrl+Alt+Del and Win+L are not possible.

## Managed by Luma Server

With [Luma Server](CORE.md#luma-server) connected and Android 11 or later, Settings has **Let Luma Server manage this tablet**. The PC can then install apps on it, switch them off, and change settings such as brightness and size, under **Analytics server**, **Tablets it manages**. The server also keeps this app up to date, unless that is switched off there. All of it is off until somebody sets it up here:

1. Press *Set it up*, then *Open Android's page*. Allow notifications.
2. In Android's settings, turn on **Wireless debugging** and allow it always on this network. If Android has no such page, tap the build number under *About tablet* seven times first.
3. Tap **Wireless debugging**, then **Pair device with pairing code**. Leave that open, pull down the notifications and type the six digits into Luma's.

Wireless debugging then stays on. It is encrypted and lets only paired keys in, but whoever has the server's key can do almost anything on the tablet. After a restart the app switches it on again and tells the server the new port. For that the server gives the app the right `WRITE_SECURE_SETTINGS`, which it uses for nothing else. Android asks again in another network, or when the router's hardware changes. *Stop managing* ends it and switches wireless debugging off.

## What the screens mean

- A button is lit when the PC reports that state, never because it was pressed. A tick means Core confirmed the command. A command is never sent twice, also not after a lost connection.
- With Unraid or services set up on [Luma Server](CORE.md#luma-server) there is a page **Server**: free space, temperatures and problems of the drives, containers, and which services answer. It only shows them, and does not need the PC.
- While the PC is away its last readings are not shown. With [Luma Server](CORE.md#luma-server) connected to the PC, Home says when it was last seen and what it was doing, Activity shows its last report with the time it is from, and **History** has months and years at any time. The tablet gets its access to the server from the PC, so there is nothing to set up on it. It has to be connected to the PC once after the server was, or while that happens. Settings says whether the tablet has its access, and why not. The tablet also leaves a copy of its stream deck there, and a new tablet can take it over in Settings.
- What is unusual on the PC, such as a hot graphics card, a full drive or a program that takes far more than usual, appears at the bottom of the screen, and over the picture of a running game. It stays until somebody touches it or it is over. Settings can turn that off.
- After five minutes without a touch the tablet shows the background of the PC's desktop, and while a game runs that game's picture, with the PC's readings on it. If the background is one picture across several monitors, it is the main monitor's part. The tablet keeps a copy, so it is there while the PC is off too, then without readings. Pictures exist for Steam games. Other games keep the desktop, with their name on it. The first touch just brings the screen back. A running game keeps its picture. Without one only a clock is left after an hour. In Settings the time can be changed, or the screen only dims instead.
- Against burn-in the picture moves from side to side, and the readings change between bottom and top every six minutes.
- The app is connected only while it is on the screen.

## Lights

**Lights** has every lamp that Luma knows: on and off, brightness, colour, white, effects and DreamView, and the scenes. It needs the right *lights*, which a tablet gets when it is let in.

With [Home Assistant on Luma Server](CORE.md#luma-server) its lamps and scenes are there too, also while the PC is off. A lamp that both know appears once. What goes which way:

| | |
|---|---|
| On, off, brightness, colour, white | Through Home Assistant if the lamp is there, so its automations and Alexa's view are right at once. Otherwise, or when it does not answer, through the PC |
| Effects | Through the PC. While it is off Luma Server plays them, if it knows how: those that only run on the PC are not in the list then |
| DreamView, Luma's own scenes, lights on USB | Through the PC. They need it to be on |
| Any change to a lamp that shows an effect at that moment | Through the PC, which has to end the effect first |

**Adjust**, or a second tap on the effect that is on, sets that effect for this lamp alone, as the PC's panel does: the own settings of an HTML effect, colours and speed of a built-in one, and for DreamView the part of the screen. *Use the shared settings again* returns an HTML effect to what all lamps have in common.

The page shows a change at once and what the lamp reports after about eight seconds. Luma asks its lamps every few seconds, Home Assistant asks Govee lamps every 30.

## Luma AI

**Luma AI** sends a request in words to the [model on the PC](CORE.md#luma-ai), which writes one command for it. What only looks things up runs at once. Anything else is shown and waits for *Run*, with a warning where Luma cannot undo it. Files that it finds are listed with their place on the PC. Nothing runs on the tablet, and nothing goes anywhere but to the PC. What is on the web opens in the PC's browser.

It needs the PC to be on and no game to run. The model is set up on the PC, with the sparkles in its top bar. A tablet that was paired before this existed asks the PC for that right once. Whoever holds the unlocked tablet can use it, so remove it under **Tablet and phone** on the PC if it gets lost.

## Security

The connection is TLS with the certificate pinned at pairing, as described in [CORE.md](CORE.md#pairing). The token is encrypted with a key in Android's Keystore and is not part of backups. Pictures of games are loaded from Steam, which can be switched off.

Android accepts an update only if it is signed with the same key as the app that is there. GitHub signs with the key in the repository secret `LUMA_KEYSTORE`: a PKCS12 file with the alias `luma` and the password `luma-tablet`, as base64. Whoever has that file can make updates for the installed app, so it is not in this repository. While the secret is missing every build gets a new key. Such an app installs, but to update it the old one has to be removed first and the tablet paired again.

## Build and test

`android/link` is the connection in plain Kotlin and builds without the Android SDK. `android/app` is the app.

```sh
cd android
./gradlew -PlinkOnly :link:test
./gradlew :app:testDebugUnitTest :app:assembleRelease
```

The tests of the app draw every screen with sample data into `app/build/screens`. `tests/tablet.py` tries the finished APK on an emulator against a stand-in for Core. GitHub does that with Android 10 and 16. With `LUMA_HOST` and `LUMA_CODE` the tests of `link` also run against a real Core, and with `LUMA_PRESS`, a program that presses a button of the question on the PC, also pairing with a click.

## Not there yet

Phone layouts, folders and profiles per app on the deck, editing rules and album pictures.
