# GiiiCon native app (#11). Needs the ESP32-S3 toolchain on PATH (ESP-IDF's export.sh).
#   make          build app.elf
#   make check    run the device's own checker on it (build/host/giii_native_check)
#   make package  app.giii, unsigned (add KEY=publisher.pem to sign)
GIIICON ?= ../../..
CC := xtensa-esp32s3-elf-gcc
CFLAGS := -Os -mlongcalls -fPIC -ffunction-sections -fdata-sections -fvisibility=hidden \
          -Wall -Werror -I$(GIIICON)/sdk/native/include
LDFLAGS := -shared -nostdlib -nostartfiles -e giii_native_main -Wl,--gc-sections
SRCS := $(wildcard src/*.c)

pkg/app.elf: $(SRCS)
	mkdir -p pkg
	cp manifest.json pkg/
	$(CC) $(CFLAGS) $(LDFLAGS) $(SRCS) -lgcc -o $@

check: pkg/app.elf
	$(GIIICON)/build/host/giii_native_check $<

package: pkg/app.elf check
	uv run --project $(GIIICON)/tools giii pack pkg --out app.giii $(if $(KEY),--key $(KEY))

clean:
	rm -rf pkg app.giii

.PHONY: check package clean
