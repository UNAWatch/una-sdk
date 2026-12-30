---
name: una-store-submit
description: Prepare a UNA Watch app release for the UNA app store (apps.unawatch.com) - store APP_ID, app-manifest.json with minKernelVersion stamped, a clean tagged build, validation and the upload zip - for the developer to upload and publish. Also covers listing an open-source app under the SDK's Community Apps. Use when releasing, publishing or submitting a UNA Watch app.
---

# Prepare a UNA Watch app for the store

You prepare everything. The developer signs in to the store, uploads and publishes. Never
upload or publish for them, and don't ask for their store credentials.

Apps are published through the store portal, <https://apps.unawatch.com>. An open-source app can
also be listed in the SDK docs (see the end).

## 1. Store APP_ID

A store app needs the ID the store issues, not a locally made one. The developer:
1. signs in at <https://apps.unawatch.com>;
2. clicks **Add New**;
3. enters the app name and a short description, then clicks **Generate**;
4. copies the **App ID** from the app's page.

Then you:
- set it as `APP_ID` in the app's `CMakeLists.txt`;
- set the same ID in the simulator's CMake definitions, if the app has a CMake simulator;
- reconfigure (`cmake -S ... -B build`, not just a rebuild).

The phone app matches new versions of an app to the installed one by this ID, so it must never
change between versions.

## 2. Agree the version

Confirm the release version with the developer, for example `1.2.0`. The manifest and the tag
both carry it.

## 3. app-manifest.json

The manifest tells the phone app and the store about the app. It isn't installed on the watch.
Keep it at the app's root as `app-manifest.json`, committed with the app. (The examples'
`Output/` folder ignores everything but `Output/Release/`.) It must be strict JSON, with no
comments.

```json
{
  "manifest_version": 1,
  "type": ["activity"],
  "name": "My App",
  "icon": "icon.png",
  "binary": "MyApp_1.2.0.uapp",
  "appVersion": "1.2.0",
  "minKernelVersion": "1.4.0",
  "requiredHardware": ["GPS", "HR"],
  "description": "One or two sentences for the store listing.",
  "id": "03AD5A741E38A35F",
  "supportsLaps": false,
  "supportsDistance": false,
  "supportsTrack": false,
  "supportsHeartbeat": false,
  "supportsElevation": false,
  "supportsStep": false,
  "supportsSpeed": "none",
  "customMeasures": [],
  "stravaExport": false
}
```

| Key | Value |
|---|---|
| `manifest_version` | Always `1`. |
| `type` | One or more of `activity`, `utility`, `glance`, `clockface`, matching `APP_TYPE`. |
| `name`, `description` | As shown in the store and phone app. |
| `icon` | The icon's path inside the zip. |
| `binary` | The `.uapp` file name inside the zip, exactly as the release build will name it (skill `una-build-uapp`). |
| `appVersion` | The agreed version (`1.2.0`). |
| `minKernelVersion` | Set by the SDK's tool (below), never by hand below its floor. |
| `requiredHardware` | Hardware the app can't work without: `GPS`, `ACCELEROMETER`, `HR`, and so on. |
| `id` | The store `APP_ID`. |
| `supports*`, `customMeasures`, `stravaExport` | Activity apps: what the phone app shows for a recorded activity. Use `false`, `"none"` and `[]` for other types. |
| `configFile`, `configFields` | Only if the app asks the phone for settings. |

The full list of keys, including custom metrics and config fields, is in the SDK's
`Docs/app-config-json.md` and `Docs/app-config-fields.md`.

### minKernelVersion

The app needs a watch firmware that provides the SDK interface (ABI) it was built against. The
SDK maps that ABI to the lowest firmware version. Stamp it from the SDK the app is built with:

```bash
python3 "$UNA_SDK/Utilities/Scripts/app_packer/min_kernel_version.py" --stamp app-manifest.json
python3 "$UNA_SDK/Utilities/Scripts/app_packer/min_kernel_version.py" --check app-manifest.json
```

`--stamp` raises the value to the floor and keeps a higher one. A higher value is allowed when the
app needs a specific firmware fix; a lower one is not.

### Validate the manifest

The store refuses an upload whose manifest has a key it doesn't accept. Check every manifest:

```bash
python3 "$UNA_SDK/Utilities/Scripts/app_packer/validate_app_config.py" --check app-manifest.json
```

If the manifest has `configFields`, also compare them with the app's field table:

```bash
python3 "$UNA_SDK/Utilities/Scripts/app_packer/validate_app_config.py" --check app-manifest.json \
    --check-bounds Software/Libs/Sources/<file holding the SDK::AppConfig::Field table>.cpp
```

## 4. Commit, tag and build

The release build must come from a committed, tagged state:

1. Commit the manifest and any last changes.
2. `git status` is clean: no uncommitted changes. A tagged commit with uncommitted
   changes or untracked files builds as `<version>-dirty`, unless `BUILD_VERSION` is set. The
   version is read when CMake configures, so it doesn't show changes made after that.
3. Tag the release commit `apps-v<major>.<minor>.<patch>`, for example `apps-v1.2.0`. Pushing
   the tag is the developer's call.
4. Build from scratch: delete `build/`, configure, build (skill `una-build-uapp`).
5. Check the build log:
   - the packer's `ID` line matches the store `APP_ID`;
   - the `.uapp` name carries the plain version (`MyApp_1.2.0.uapp`), with no commit count,
     hash or `-dirty`, and matches the manifest's `binary`.
6. Run the unit tests (skill `una-unit-test`) and a scripted simulator run (skill `una-simulator`)
   on that build.
7. Have the developer test that exact `.uapp` on a watch (skill `una-test-on-watch`).

If anything has to change after tagging, fix it in a new commit and tag a new version.

## 5. The upload zip

A zip holding, at its root:
- the `.uapp`;
- `app-manifest.json`;
- the icon named by `icon` (a PNG; the app's `Resources/icon_60x60.png` is the usual source);
- each icon named by a `customMeasures` entry, at the path its `icon` gives.

Preview screenshots aren't part of the upload (see the hand-over).

Stage the files in a new temporary folder, so nothing from an earlier release goes in and no
existing folder is touched. If `MyApp_1.2.0.zip` already exists, ask the developer before
replacing it; the commands below stop rather than overwrite it. They cover an app without custom
measures; for one with them, also copy each measure's icon into the staging folder at the path
its `icon` gives, before zipping.

```bash
(
  set -e
  if [ -e MyApp_1.2.0.zip ]; then echo "MyApp_1.2.0.zip exists" >&2; exit 1; fi
  stage=$(mktemp -d)
  cp Output/MyApp_1.2.0.uapp app-manifest.json "$stage"/
  cp Resources/icon_60x60.png "$stage"/icon.png
  out="$PWD/MyApp_1.2.0.zip"
  (cd "$stage" && zip -r "$out" .)
  rm -rf "$stage"
)
```

```powershell
$ErrorActionPreference = 'Stop'
if (Test-Path MyApp_1.2.0.zip) { throw 'MyApp_1.2.0.zip exists' }
$stage = New-Item -ItemType Directory (Join-Path ([IO.Path]::GetTempPath()) ([guid]::NewGuid()))
Copy-Item Output\MyApp_1.2.0.uapp, app-manifest.json $stage
Copy-Item Resources\icon_60x60.png (Join-Path $stage icon.png)
Compress-Archive -Path (Join-Path $stage '*') -DestinationPath MyApp_1.2.0.zip
Remove-Item -Recurse $stage
```

Before handing it over, check:
- `binary`, `icon` and each custom measure's `icon` name files that are in the zip;
- `id` equals the build's ID;
- `appVersion` equals the version in the `.uapp`'s file name (`1.2.0` in `MyApp_1.2.0.uapp`).

## 6. Hand over

Give the developer:
- the zip's path;
- the version;
- the `minKernelVersion`;
- what was tested, and where.

Then the steps they take on the store:
1. Open the app's page and go to the **Version** tab.
2. Click **Upload New** and choose the zip.
3. After the upload succeeds, click **Release**, then **Confirm and Publish**.

Preview screenshots are added on the app's **Details** tab, under **Preview images of your app**,
one image at a time, then **Save Changes**. The store takes up to 10: JPEG or PNG up to 1 MB, or
GIF up to 2 MB, each at most 4096 pixels wide and high. Scripted simulator screenshots work well
(skill `una-simulator`); offer to make them.

## Open-source apps: the Community Apps list

`Examples/Apps/` holds the apps that ship with the watch, so a developer's own app is not added
there. Its source stays in the developer's public repository, with an open-source licence, and the
app is published through the store as above. It can then be listed under **Community Apps** in
`Docs/community-support.md` of <https://github.com/UNAWatch/una-sdk>: a pull request that adds one
line, a link to the repository with a one-sentence description and optionally the store page.
Opening the pull request is the developer's decision.
