# The app's own update

Menu > App update, and by itself at the app's start. Rules from the owner's P3R port. `UpdateRules` (which release, which
addresses), `UpdateDownload` (resume, checksum), `UpdateNet` (https), `UpdatePage` (rows), `Updates` (state, install),
`UpdateReceiver` (Android's answer). `AppUpdater` and `UpdateCatalog` of the shared folder are another port's, not used.

## Where from
`MT_UPDATE_REPO` of `tools/mt/build-apk.sh`: `owner/name` of a public GitHub repository, `ducvd89/metaphor-android` when
not set. `MT_UPDATE_REPO=` (empty): the menu says there is no update source and nothing is asked. The app has no key and
sends nothing about the player or the device (User-Agent `metaphor-android-updater`).

## What a release has to be
| | |
|---|---|
| tag | the version and nothing else: `v0.9.24` (`0.9.24` and a fourth number work too) |
| kind | a normal release; drafts and pre-releases are ignored |
| file | exactly `Metaphor-Android-0.9.24.apk`, the tag's version without the v; other files are ignored |
| checksum | the file's `digest` (`sha256:...`), which GitHub works out itself at the upload. Without it the version is refused, and the menu says why. Notes are not read |
| APK | `versionName` equal to the tag, `versionCode` higher than the last, package `com.ducvd89.metaphor`, signed with the SAME key |
| size | 1 GB at most |

`gh release view <tag> --repo <repo> --json assets` shows the digest. Never replace a release's file: make a new version.
`build-apk.sh` writes `Metaphor-Android-debug.apk`; rename it for the release.
The key: `build-apk.sh` signs with `out/mt-app/test.keystore` and makes a new one in an `out` folder that has none. An app
signed with another key cannot be updated: it says so and stays as it is. So every release needs the one key the
installed apps have, and that file has to be kept safe (never in git).

## Which is newer
The three or four numbers of the tag against those of the installed `versionName`, as numbers (0.9.100 > 0.9.24). Of all
releases the highest that can be taken. The same or an older one is never offered. No release at all is no error: "There
is no release yet". Before the install the APK's `versionCode` has to be higher too.

## How it goes
- At the app's start, with no game running: every 12 hours at most, 1 hour after a failure. "Check automatically" turns it off.
- A new version is downloaded in the background, also while playing; by itself only over a network that costs nothing. It
  goes on where it stopped, also after the app was closed (`cache/app-update`). Twice the size + 64 MB have to be free.
- Only https, only `github.com/<repo>/releases/download/...`, `objects.githubusercontent.com` and
  `release-assets.githubusercontent.com`; every redirect is checked.
- Size and SHA-256 are checked after the download and again right before the install.
- Offered at the app's start before the game starts, or on the start page; "Later" is quiet for a day for that version. The
  menu always has it.
- Install: "Save first" when a game runs, then the game stops, the saves are backed up (if that fails: asked), package, key
  and version are checked, and Android asks. The first time Android wants the permission "install unknown apps".
- Not while the game runs: checks by itself, and offers.

## Tests
`tests/mt/update/run.sh` (versions, list, addresses, resume, checksum; a made-up GitHub), `tests/mt/menu/run.sh` (the page).

## To try on a device (needs a release)
1. No release: Check now says so. No network: said. "Check automatically" off: nothing in the log at a start.
2. A release with a higher version and the same key: found, downloaded; close the app half way and open it again; install
   from the menu with a game running; saves and settings are there; the app opens again (Android may not allow that).
3. One signed with another key: refused, the app stays.
