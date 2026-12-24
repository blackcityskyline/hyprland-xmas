PKGS := hyprland pixman-1 libdrm pangocairo libinput libudev wayland-server xkbcommon lua nlohmann_json

SRC := src/main.cpp src/garland.cpp src/drifts.cpp src/surfaces.cpp src/glints.cpp

xmas.so: $(SRC) $(wildcard src/*.hpp src/*.vert src/*.frag)
	$(CXX) -shared -fPIC --no-gnu-unique -std=c++2b -O2 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -DWLR_USE_UNSTABLE \
		$$(pkg-config --cflags $(PKGS)) $(SRC) -o $@ -lGLESv2

install-tool:
	install -d $(HOME)/.local/bin $(HOME)/.local/share/hyprland-xmas
	install -m 755 tools/xmas-prep $(HOME)/.local/bin/xmas-prep
	install -m 755 tools/prep.py $(HOME)/.local/share/hyprland-xmas/prep.py
	install -m 755 tools/xmas-skwd-hook $(HOME)/.local/bin/xmas-skwd-hook
	install -d $(HOME)/.local/share/hyprland-xmas/snow
	install -m 644 tools/snow/analyze.py tools/snow/rules.py tools/snow/render.py $(HOME)/.local/share/hyprland-xmas/snow/

test:
	$(CXX) -std=c++2b -O2 -Wall -Wextra -I src tests/curve_test.cpp -o /tmp/xmas_curve_test && /tmp/xmas_curve_test
	$(CXX) -std=c++2b -O2 -Wall -Wextra -Wno-missing-field-initializers -I src tests/score_test.cpp -o /tmp/xmas_score_test && /tmp/xmas_score_test
	$(CXX) -std=c++2b -O2 -Wall -Wextra -I src tests/deposit_test.cpp -o /tmp/xmas_deposit_test && /tmp/xmas_deposit_test

clean:
	rm -f xmas.so
.PHONY: clean install-tool
