DEVKITPRO ?= /opt/devkitpro
include $(DEVKITPRO)/libounce/switch2_rules

TARGET := game-key-card-placeholder-installer
APP_TITLE := Game-Key Card Placeholder Installer
APP_AUTHOR := Kupie
APP_VERSION := 0.1a
NROFLAGS := --nacp=$(TARGET).nacp --icon=icon.jpg

ARCH := $(SWITCH2_CPU) -mtp=soft -fPIE
CFLAGS := -std=gnu11 -g -O2 -Wall -Wextra -Werror $(ARCH) \
          -Iinclude -I$(LIBNX)/include -I$(PORTLIBS)/include \
          -I$(PORTLIBS)/include/freetype2
LDFLAGS := -specs=$(LIBNX)/switch.specs -g $(ARCH) -Wl,-Map,$(TARGET).map
LIBS := -lfreetype -lharfbuzz -lpng -lbz2 -lz -lm -lnx
OFILES := $(patsubst source/%.c,build/%.o,$(wildcard source/*.c))

.DEFAULT_GOAL := all
.PHONY: all clean
all: $(TARGET).nro

build:
	mkdir -p $@

build/%.o: source/%.c | build
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -MF $(@:.o=.d) -c $< -o $@

$(TARGET).elf: $(OFILES)
	$(CC) $(LDFLAGS) $(OFILES) -L$(LIBNX)/lib -L$(PORTLIBS)/lib $(LIBS) -o $@

$(TARGET).nro: $(TARGET).elf $(TARGET).nacp icon.jpg

clean:
	rm -rf build $(TARGET).elf $(TARGET).nro $(TARGET).nacp $(TARGET).map

-include $(OFILES:.o=.d)
