# Luma on a tablet

An Android app for a tablet beside the PC. It can be the tablet's home screen. It shows the PC's load, the running game with its frame rate, what is playing, and activity. Its buttons run commands of [Luma Core](CORE.md), and it can wake the PC.

It needs Android 10 or later. It was made for a Galaxy Tab S4 in landscape. Phones are not laid out yet.

## Install and connect

1. On the tablet, open [Luma-Tablet.apk](https://github.com/Ambatuenjoyer/Luma/releases/download/nightly/Luma-Tablet.apk) and allow the browser to install it.
2. On the PC, search for **Luma Devices**, turn on network access and press *Pair a device*.
3. Type the code on the tablet. It finds the PC by itself if both are in the same network. Otherwise type the address that Luma Devices shows.

To use it as the home screen, open Settings in the app, then *Choose the home screen*. **Apps** in the sidebar has the tablet's own apps, and Settings leads to Android's settings, where another home screen can be chosen again.

A newer version installs over the old one: Settings, *Get the newest version*. It does not update by itself. This needs the signing key described under [Security](#security).

## Waking the PC

The tablet sends a Wake-on-LAN packet into the home network. Nothing on the PC takes part, so it works while the PC sleeps or is off, if the PC allows it: switch on Wake-on-LAN in the BIOS and for the network card in Windows. After a full shutdown many PCs also need *fast startup* off. Wake-on-LAN over Wi-Fi often does not work. The PC tells its hardware address while connected, so the tablet has to have been connected once.

Sleep, restart and shutdown are missing on purpose: Core asks for approval at the PC.

## What the screens mean

- A button is lit when the PC reports that state, never because it was pressed. A tick means Core confirmed the command. A command is never sent twice, also not after a lost connection.
- While the PC is away its last readings are not shown.
- After the chosen time without a touch the screen dims, and a button still works with one touch. After twice that time only a clock is left, and the first touch just brings the screen back. Everything moves by a few points each minute against burn-in.
- The app is connected only while it is on the screen.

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

The tests of the app draw every screen with sample data into `app/build/screens`. `tests/tablet.py` tries the finished APK on an emulator against a stand-in for Core. GitHub does that with Android 10 and 16. With `LUMA_HOST` and `LUMA_CODE` the tests of `link` also run against a real Core.

## Not there yet

Phone layouts, folders and profiles per app on the deck, single light colours, Unraid, automation and album pictures.
