PKGS := hyprland pixman-1 libdrm pangocairo libinput libudev wayland-server xkbcommon lua

xmas.so: src/main.cpp src/flake.vert src/flake.frag
	$(CXX) -shared -fPIC --no-gnu-unique -std=c++2b -O2 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -DWLR_USE_UNSTABLE \
		$$(pkg-config --cflags $(PKGS)) src/main.cpp -o $@ -lGLESv2

clean:
	rm -f xmas.so
.PHONY: clean
