PKGS := hyprland pixman-1 libdrm pangocairo libinput libudev wayland-server xkbcommon lua

SRC := src/main.cpp src/garland.cpp src/drifts.cpp

xmas.so: $(SRC) $(wildcard src/*.hpp src/*.vert src/*.frag)
	$(CXX) -shared -fPIC --no-gnu-unique -std=c++2b -O2 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -DWLR_USE_UNSTABLE \
		$$(pkg-config --cflags $(PKGS)) $(SRC) -o $@ -lGLESv2

clean:
	rm -f xmas.so
.PHONY: clean
