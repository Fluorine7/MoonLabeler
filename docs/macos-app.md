# macOS App

Apple Silicon (M1 or newer), **macOS 14.4+**. Download and opening instructions: [user guide](../README.zh-CN.md#下载与打开).

## Local build

Use an isolated Python 3.12+ environment with the project dependencies, `astropy`, `wgpu>=0.32,<0.34` and `pyinstaller==6.22.3`. The release environment uses Python 3.12.15. Install the project to build its private minimal OpenCV:

```bash
/path/to/python -m pip install --no-deps .
./build-macos.command /path/to/python
```

Output: `dist/MoonLabeler.app` and `dist/MoonLabeler-<version>-macos-arm64.zip`. The script bundles offline ephemerides, checks ARM64 dependencies and their minimum OS versions, verifies signatures, and runs the packaged functional checks before creating the ZIP.

## Qt compatibility

The PySide6/Shiboken6 6.12.1 PyPI bindings require macOS 26 despite their macOS 14 wheel tags. For macOS 14.4 support, use bindings rebuilt from the unmodified [v6.12.1 source](https://github.com/pyside/pyside-setup/tree/64a6b68ee0c82fe10e73235113f6362593c33a9a), against the official Qt 6.12.1 SDK with Clang 22.1.8:

```bash
python setup.py bdist_wheel --qtpaths=<SDK>/bin/qtpaths \
  --module-subset=Core,Gui,Widgets,Network,DBus,Svg --parallel=4 \
  --macos-arch=arm64 --macos-deployment-target=14.4 --standalone
```

Set `MACOSX_DEPLOYMENT_TARGET=14.4`, `CMAKE_PREFIX_PATH` to the SDK and `CMAKE_IGNORE_PREFIX_PATH=/opt/homebrew`; disable optional Qt6Qml and Qt6UiTools discovery. Use upstream `create_wheels.py --no-examples --build-dir=<build-dir>` to create the split Essentials/Shiboken wheels and install them in the packaging environment. The bundle check rejects incompatible binaries.

## Verification and release

Audit the complete set of installed build dependencies, including locally built wheels. Record their installed package names and versions before adding auditing tools. Run the following in an isolated audit environment with both pip-audit and PyInstaller installed.

```bash
python tools/audit_ci.py build/macos-audit-requirements.txt --bundle dist/MoonLabeler.app
```

The release check inspects the executable and supporting files. It rejects builds that include Pillow’s unused ImageMath module or its native extension. The temporary handling of CVE-2026-137940 applies only to this verified subset of Pillow 13.0.0 and expires on 2027-02-01 UTC or when the audit lists a fix.

`build-macos.command` checks the macOS 14.4 deployment target and runs bundled dependency, offline registration, image-reading, project and PNG/SVG checks. The **macOS App compatibility** workflow verifies the SHA-256 of the locally built Release ZIP and runs it on macOS 15 and 26, including Cocoa startup. Testing on macOS 14 itself requires a separate machine since [GitHub retired its macOS 14 runners](https://github.com/actions/runner-images/issues/13518).

Release attachments contain only the macOS and Windows app ZIPs. Keep reports and intermediate files in local output or Actions artifacts.

The app is ad-hoc signed and is not Apple-notarized. Its cache and preferences are stored under `~/Library/Caches/MoonLabeler`.
