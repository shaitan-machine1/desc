# SPDX-License-Identifier: GPL-3.0-only
CC ?= cc
PKG_CONFIG ?= pkg-config
CFLAGS ?= -O2
BUILD_DIR ?= build

shared := usr/lib/desc
backend := $(shared)/dinit
programs := $(shared)/xdisplay $(shared)/wait-for-bus-name \
  $(backend)/run $(backend)/terminate-session $(backend)/launch-bus \
  $(backend)/niri/run $(backend)/niri/finish $(backend)/niri/launch-niri \
  $(backend)/plasma/run $(backend)/plasma/finish $(backend)/plasma/launch-kwin $(backend)/plasma/launch-ksmserver

.PHONY: all install clean
all: $(addprefix $(BUILD_DIR)/,$(programs))

$(BUILD_DIR)/$(shared)/wait-for-bus-name: private CPPFLAGS += $(shell $(PKG_CONFIG) --cflags dbus-1)
$(BUILD_DIR)/$(shared)/wait-for-bus-name: private LDLIBS += $(shell $(PKG_CONFIG) --libs dbus-1)
$(BUILD_DIR)/%: root/%.c $(wildcard include/*.h)
	mkdir -p "$(@D)"
	$(CC) -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE -Iinclude $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o "$@" "$<" $(LDLIBS)

install: all
	@set -e; for file in $(programs); do \
	  mkdir -p "$(DESTDIR)/$${file%/*}"; \
	  install -m755 "$(BUILD_DIR)/$$file" "$(DESTDIR)/$$file"; done
	@set -e; for src in $$(find root/usr \( -type f ! -name '*.c' -o -type l \)); do \
	  file=$${src#root/}; mkdir -p "$(DESTDIR)/$${file%/*}"; \
	  if [ -L "$$src" ]; then cp -P "$$src" "$(DESTDIR)/$$file"; \
	  else install -m644 "$$src" "$(DESTDIR)/$$file"; fi; done
	mkdir -p "$(DESTDIR)/usr/share/doc/desc" "$(DESTDIR)/usr/share/licenses/desc"
	install -m644 README.md docs/contract.md "$(DESTDIR)/usr/share/doc/desc/"
	install -m644 LICENSE "$(DESTDIR)/usr/share/licenses/desc/LICENSE"

clean:
	rm -rf "$(BUILD_DIR)"
