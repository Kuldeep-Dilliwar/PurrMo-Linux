PREFIX ?= /usr/local
BUILD_DIR ?= build
BUILD_TYPE ?= Release
DESTDIR ?=
CMAKE_FLAGS ?=
JOBS ?= $(shell nproc 2>/dev/null || echo 4)

.PHONY: all configure build test run install uninstall deps clean help

all: build

configure:
	cmake -S . -B "$(BUILD_DIR)" \
		-DCMAKE_BUILD_TYPE="$(BUILD_TYPE)" \
		-DCMAKE_INSTALL_PREFIX="$(PREFIX)" \
		$(CMAKE_FLAGS)

build: configure
	cmake --build "$(BUILD_DIR)" -j"$(JOBS)"
	@echo "Built ./$(BUILD_DIR)/purrmo cleanly."

test: build
	@if [ ! -x "./$(BUILD_DIR)/purrmo_tests" ]; then \
		echo "purrmo_tests was not built (missing Qt6 Test or PURRMO_BUILD_TESTS=OFF)."; \
		exit 1; \
	fi
	QT_QPA_PLATFORM=offscreen QT_FORCE_STDERR_LOGGING=1 "./$(BUILD_DIR)/purrmo_tests"

run: build
	"./$(BUILD_DIR)/purrmo"

install: build
	DESTDIR="$(DESTDIR)" cmake --install "$(BUILD_DIR)" --prefix "$(PREFIX)"
	@if [ -z "$(DESTDIR)" ]; then \
		if command -v update-desktop-database >/dev/null 2>&1; then \
			update-desktop-database "$(PREFIX)/share/applications" >/dev/null 2>&1 || true; \
		fi; \
		if command -v gtk-update-icon-cache >/dev/null 2>&1; then \
			gtk-update-icon-cache -f -t "$(PREFIX)/share/icons/hicolor" >/dev/null 2>&1 || true; \
		fi; \
	fi
	@echo "Installed PurrMo to $(DESTDIR)$(PREFIX)/bin/purrmo"

uninstall:
	rm -f \
		"$(DESTDIR)$(PREFIX)/bin/purrmo" \
		"$(DESTDIR)$(PREFIX)/share/applications/purrmo.desktop" \
		"$(DESTDIR)$(PREFIX)/share/icons/hicolor/scalable/apps/purrmo.svg" \
		"$(DESTDIR)$(PREFIX)/share/licenses/purrmo/LICENSE"
	-rmdir "$(DESTDIR)$(PREFIX)/share/licenses/purrmo" 2>/dev/null || true
	@if [ -z "$(DESTDIR)" ] && command -v update-desktop-database >/dev/null 2>&1; then \
		update-desktop-database "$(PREFIX)/share/applications" >/dev/null 2>&1 || true; \
	fi
	@echo "Uninstalled PurrMo from $(DESTDIR)$(PREFIX)"

deps:
	@SUDO=""; \
	if [ "$$(id -u)" -ne 0 ] && command -v sudo >/dev/null 2>&1; then SUDO="sudo"; fi; \
	if command -v pacman >/dev/null 2>&1; then \
		echo "Installing Arch / Manjaro / Omarchy dependencies via pacman..."; \
		$$SUDO pacman -S --needed base-devel cmake pkgconf \
			qt6-base qt6-declarative qt6-multimedia qt6-multimedia-ffmpeg \
			qt6-svg qt6-wayland qt6-imageformats \
			ffmpeg sqlite mesa libva xdg-desktop-portal; \
		echo "Note: NVIDIA owners can optionally install 'cuda' for zero-copy CUDA acceleration."; \
	elif command -v apt-get >/dev/null 2>&1; then \
		echo "Installing Debian / Ubuntu dependencies via apt-get..."; \
		$$SUDO apt-get update && $$SUDO apt-get install -y \
			build-essential cmake pkg-config \
			qt6-base-dev qt6-declarative-dev qt6-multimedia-dev qt6-svg-dev qt6-wayland \
			qml6-module-qtquick qml6-module-qtquick-controls qml6-module-qtquick-layouts \
			qml6-module-qtquick-shapes qml6-module-qtmultimedia \
			libavformat-dev libavcodec-dev libavutil-dev libswscale-dev libswresample-dev \
			libsqlite3-dev libgl-dev libva-dev ffmpeg xdg-desktop-portal; \
		echo "Note: NVIDIA owners can optionally install 'nvidia-cuda-toolkit' for CUDA acceleration."; \
	elif command -v dnf >/dev/null 2>&1; then \
		echo "Installing Fedora dependencies via dnf..."; \
		$$SUDO dnf install -y gcc-c++ cmake pkgconf-pkg-config \
			qt6-qtbase-devel qt6-qtdeclarative-devel qt6-qtmultimedia-devel \
			qt6-qtsvg-devel qt6-qtwayland ffmpeg-free-devel ffmpeg-free \
			sqlite-devel mesa-libGL-devel libva-devel xdg-desktop-portal; \
	elif command -v zypper >/dev/null 2>&1; then \
		echo "Installing openSUSE dependencies via zypper..."; \
		$$SUDO zypper install -y gcc-c++ cmake pkg-config \
			qt6-base-devel qt6-declarative-devel qt6-multimedia-devel \
			qt6-svg-devel qt6-wayland ffmpeg-devel ffmpeg \
			sqlite3-devel Mesa-libGL-devel libva-devel xdg-desktop-portal; \
	else \
		echo "Unsupported package manager. Install Qt6 (Core, Gui, OpenGL, Qml, Quick, QuickControls2, QuickShapes, Multimedia, DBus), FFmpeg libs, SQLite3, CMake >= 3.24, and a C++17 compiler."; \
		exit 1; \
	fi

clean:
	rm -rf "$(BUILD_DIR)"

help:
	@echo "PurrMo Build & Install Targets:"
	@echo "  make deps        Install system dependencies (Arch / Ubuntu / Debian / Fedora / openSUSE)"
	@echo "  make             Configure and build PurrMo (Release)"
	@echo "  make test        Run PurrMo offline unit + GPU compute + video encoder tests"
	@echo "  make run         Launch PurrMo GUI"
	@echo "  sudo make install Install system-wide to $(PREFIX) (or use PREFIX=~/.local)"
	@echo "  sudo make uninstall Remove PurrMo from $(PREFIX)"
	@echo "  make clean       Remove $(BUILD_DIR)/"
	@echo ""
	@echo "Optional variables: PREFIX=/usr/local  BUILD_TYPE=Release  CMAKE_FLAGS=-DPURRMO_ENABLE_CUDA=OFF"
