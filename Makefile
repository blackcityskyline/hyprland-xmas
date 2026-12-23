PKGS := hyprland pixman-1 libdrm pangocairo libinput libudev wayland-server xkbcommon lua nlohmann_json

SRC := src/main.cpp src/garland.cpp src/drifts.cpp src/surfaces.cpp src/glints.cpp

xmas.so: $(SRC) $(wildcard src/*.hpp src/*.vert src/*.frag)
	$(CXX) -shared -fPIC --no-gnu-unique -std=c++2b -O2 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -DWLR_USE_UNSTABLE \
		$$(pkg-config --cflags $(PKGS)) $(SRC) -o $@ -lGLESv2

test:
	$(CXX) -std=c++2b -O2 -Wall -Wextra -I src tests/curve_test.cpp -o /tmp/xmas_curve_test && /tmp/xmas_curve_test

clean:
	rm -f xmas.so
.PHONY: clean
