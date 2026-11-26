# Claude (2026-11-16): сборка консольного эмулятора TS-10/TS-12 под Linux
# ПОЧЕМУ Makefile, а не CMake: на первом шаге ничего, кроме компилятора, не нужно; CMake добавим вместе с VST3
CXX ?= g++
CC  ?= gcc
CXXFLAGS ?= -O2 -std=c++17 -Wall -Wno-unused-function
CFLAGS   ?= -O2
INC = -Imusashi -Isrc

MUSASHI_OBJ = build/m68kcpu.o build/m68kops.o build/m68kdasm.o build/softfloat.o
CORE_OBJ    = build/ts10.o build/fdc.o build/duart.o build/es5506.o build/es5510.o

all: ts10-cli

build:
	mkdir -p build

build/m68kcpu.o: musashi/m68kcpu.c | build
	$(CC) $(CFLAGS) $(INC) -c $< -o $@
build/m68kops.o: musashi/m68kops.c | build
	$(CC) $(CFLAGS) $(INC) -c $< -o $@
build/m68kdasm.o: musashi/m68kdasm.c | build
	$(CC) $(CFLAGS) $(INC) -c $< -o $@
build/softfloat.o: musashi/softfloat/softfloat.c | build
	$(CC) $(CFLAGS) $(INC) -Imusashi/softfloat -c $< -o $@

build/%.o: src/%.cpp src/*.h | build
	$(CXX) $(CXXFLAGS) $(INC) -c $< -o $@

ts10-cli: $(MUSASHI_OBJ) $(CORE_OBJ) build/ts_cli.o
	$(CXX) -o $@ $^

clean:
	rm -rf build ts10-cli
