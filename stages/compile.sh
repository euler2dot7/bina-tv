cd /run/host
gcc -O2 -Wall -o build/bina-tv launcher/bina-tv.c $(pkg-config --cflags --libs sdl2 SDL2_ttf) -lm; strip build/bina-tv
gcc -O2 -shared -fPIC -o build/shim.so test/shim.c $(pkg-config --cflags libdrm) -ldl   # only for the test machines
ls -la build/bina-tv build/shim.so
