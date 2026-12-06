# Running tests

With Qt's `qmake` on your PATH, run from the repository root:

```sh
mkdir -p build/tests
cd build/tests
qmake ../../tests/tests.pro
make -j4
QT_QPA_PLATFORM=offscreen ./tests
```

Use a separate build directory from the app. The macOS test target disables
Cocoa integration because the offscreen platform has no native window handles;
native macOS behavior still needs testing in the app.

If reusing a test build directory after changing compiler defines (such as
`COCOA_LOADED`), run `make clean` before rebuilding. Regenerating the Makefile
with qmake alone may leave objects compiled with the previous defines.
