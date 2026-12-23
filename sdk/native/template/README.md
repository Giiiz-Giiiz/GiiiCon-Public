# GiiiCon native app template

```sh
. ~/esp/esp-idf-v5.5.4/export.sh   # the ESP32-S3 toolchain
make check                          # build pkg/app.elf and run the device's checker on it
make package                        # app.giii (unsigned; KEY=publisher.pem to sign)
giii usb install app.giii           # the device asks for Native Trust
giii usb run dev.example.native.template
```

See docs/os/native.md for the ABI, the symbol list, limits and what native code can break.
