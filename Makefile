ifeq ($(strip $(DEVKITPRO)),)
$(error "Define DEVKITPRO (instala devkitPro)")
endif

include $(DEVKITARM)/3ds_rules

# Usar siempre el compilador de devkitPro: el del sistema no conoce -march=mpcore
CC := $(DEVKITARM)/bin/arm-none-eabi-gcc
export PATH := $(DEVKITPRO)/tools/bin:$(PATH)

ifeq ($(wildcard $(CC)),)
$(error "No encuentro $(CC). Revisa que devkitARM este instalado")
endif

TARGET          := MiAlbum
APP_TITLE       := $(shell sed -n 's/^.define ALBUM_TITLE *"\(.*\)"/\1/p' source/album.h)
APP_AUTHOR      := $(shell sed -n 's/^.define ALBUM_ARTIST *"\(.*\)"/\1/p' source/album.h)
APP_DESCRIPTION := Reproductor de mi album
BUILD           := build
ARCH            := -march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft
CTRULIB         := $(DEVKITPRO)/libctru
CFLAGS          := -g -Wall -O2 -mword-relocations -ffunction-sections $(ARCH) -I$(CTRULIB)/include
LDFLAGS         := -specs=3dsx.specs $(ARCH) -L$(CTRULIB)/lib
LIBS            := -lctru -lm

all: $(TARGET).3dsx assets/banner.png

# minimp3 (decodificador MP3 de un solo archivo, CC0): se descarga si falta
source/minimp3.h:
	curl -fsSL -o $@ https://raw.githubusercontent.com/lieff/minimp3/master/minimp3.h

$(BUILD)/main.o: source/main.c source/album.h source/minimp3.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -c source/main.c -o $@

$(TARGET).elf: $(BUILD)/main.o
	$(CC) $(LDFLAGS) $^ $(LIBS) -o $@

# Icono 48x48 (menu del Homebrew Launcher) y banner 256x128 (solo para un CIA)
assets/icon.png: assets/cover.jpg
	convert $< -resize 48x48^ -gravity center -extent 48x48 $@

assets/banner.png: assets/cover.jpg
	convert $< -resize x128 -background "#0b0912" -gravity center -extent 256x128 $@

$(TARGET).smdh: assets/icon.png
	smdhtool --create "$(APP_TITLE)" "$(APP_DESCRIPTION)" "$(APP_AUTHOR)" $< $@

# El contenido de romfs/ (las pistas) se empaqueta dentro del .3dsx
$(TARGET).3dsx: $(TARGET).elf $(TARGET).smdh
	3dsxtool $< $@ --smdh=$(TARGET).smdh --romfs=romfs

clean:
	rm -rf $(BUILD) $(TARGET).elf $(TARGET).3dsx $(TARGET).smdh assets/icon.png assets/banner.png

.PHONY: all clean
