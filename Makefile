# Developer build. Players only need the finished zip in dist/.
CXX = x86_64-w64-mingw32-g++-posix
CC = x86_64-w64-mingw32-gcc-posix
B = build
CORE = par vrm atlas convert physics garments
MH = hook buffer trampoline hde/hde64
FLAGS = -std=c++20 -O2 -D_WIN32_WINNT=0x0602 -Wall -Wno-misleading-indentation -Wno-unused-function -Wno-cast-function-type
OBJ = $(CORE:%=$(B)/w_%.o) $(B)/w_dllmain.o $(B)/w_render.o $(B)/w_render12.o $(MH:%=$(B)/mh/%.o)
$(B)/dinput8.dll: $(OBJ) src/dinput8.def
	$(CXX) -shared -static -s -o $@ $^ -ld3d11
$(B)/w_render12.o: FLAGS += -msse4.1
$(B)/search.dll: $(filter-out $(B)/w_render12.o,$(OBJ)) src/render12.cpp src/dinput8.def
	$(CXX) $(FLAGS) -msse4.1 -DSEARCH_ONLY -c src/render12.cpp -o $(B)/search12.o
	$(CXX) -shared -static -s -o $@ $(filter-out $(B)/w_render12.o,$(OBJ)) $(B)/search12.o src/dinput8.def -ld3d11
$(B)/nolayout.dll: $(filter-out $(B)/w_render12.o,$(OBJ)) src/render12.cpp src/dinput8.def
	$(CXX) $(FLAGS) -msse4.1 -DNO_LAYOUT -c src/render12.cpp -o $(B)/nolayout12.o
	$(CXX) -shared -static -s -o $@ $(filter-out $(B)/w_render12.o,$(OBJ)) $(B)/nolayout12.o src/dinput8.def -ld3d11
$(B)/noshader.dll: $(filter-out $(B)/w_render12.o,$(OBJ)) src/render12.cpp src/dinput8.def
	$(CXX) $(FLAGS) -msse4.1 -DNO_SHADER -c src/render12.cpp -o $(B)/noshader12.o
	$(CXX) -shared -static -s -o $@ $(filter-out $(B)/w_render12.o,$(OBJ)) $(B)/noshader12.o src/dinput8.def -ld3d11
$(B)/stale.dll: $(filter-out $(B)/w_render12.o,$(OBJ)) src/render12.cpp src/dinput8.def
	$(CXX) $(FLAGS) -msse4.1 -DSTALE -c src/render12.cpp -o $(B)/stale12.o
	$(CXX) -shared -static -s -o $@ $(filter-out $(B)/w_render12.o,$(OBJ)) $(B)/stale12.o src/dinput8.def -ld3d11
$(B)/w_%.o: src/%.cpp $(wildcard src/*.h)
	@mkdir -p $(B); $(CXX) $(FLAGS) -c $< -o $@
$(B)/mh/%.o: third_party/minhook/src/%.c
	@mkdir -p $(dir $@); $(CC) -O2 -c $< -o $@
$(B)/convert_test: tests/convert_test.cpp $(CORE:%=src/%.cpp) $(wildcard src/*.h)
	@mkdir -p $(B); g++ -std=c++20 -O2 -g -fsanitize=address,undefined -o $@ tests/convert_test.cpp $(CORE:%=src/%.cpp) -lpthread
$(B)/match_test: tests/match_test.cpp src/physics.cpp $(wildcard src/*.h)
	@mkdir -p $(B); g++ -std=c++20 -O2 -o $@ tests/match_test.cpp src/physics.cpp
$(B)/sim_test: tests/sim_test.cpp src/physics.cpp $(wildcard src/*.h)
	@mkdir -p $(B); g++ -std=c++20 -O2 -g -fsanitize=address,undefined -o $@ tests/sim_test.cpp src/physics.cpp
$(B)/d3dgame.exe: tests/d3dgame.cpp $(B)/dinput8.dll
	$(CXX) $(FLAGS) -static -o $@ tests/d3dgame.cpp $(B)/w_par.o $(B)/w_vrm.o $(B)/w_atlas.o $(B)/w_physics.o $(B)/w_garments.o $(B)/dinput8.dll -ld3d11 -ld3dcompiler_47 -lgdi32
$(B)/d3d12game.exe: tests/d3d12game.cpp $(B)/dinput8.dll
	$(CXX) $(FLAGS) -static -o $@ tests/d3d12game.cpp $(B)/w_par.o $(B)/w_vrm.o $(B)/w_atlas.o $(B)/w_physics.o $(B)/w_garments.o $(B)/dinput8.dll -ld3d12 -ld3dcompiler_47 -lgdi32
clean:
	rm -rf $(B)
