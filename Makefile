# Developer build. Players only need the finished zip in dist/.
CXX = x86_64-w64-mingw32-g++-posix
CC = x86_64-w64-mingw32-gcc-posix
B = build
CORE = par vrm atlas convert
MH = hook buffer trampoline hde/hde64
FLAGS = -std=c++20 -O2 -D_WIN32_WINNT=0x0602 -Wall -Wno-misleading-indentation -Wno-unused-function -Wno-cast-function-type
OBJ = $(CORE:%=$(B)/w_%.o) $(B)/w_dllmain.o $(MH:%=$(B)/mh/%.o)
$(B)/dinput8.dll: $(OBJ) src/dinput8.def
	$(CXX) -shared -static -s -o $@ $^
$(B)/w_%.o: src/%.cpp $(wildcard src/*.h)
	@mkdir -p $(B); $(CXX) $(FLAGS) -c $< -o $@
$(B)/mh/%.o: third_party/minhook/src/%.c
	@mkdir -p $(dir $@); $(CC) -O2 -c $< -o $@
$(B)/convert_test: tests/convert_test.cpp $(CORE:%=src/%.cpp) $(wildcard src/*.h)
	@mkdir -p $(B); g++ -std=c++20 -O2 -g -fsanitize=address,undefined -o $@ tests/convert_test.cpp $(CORE:%=src/%.cpp) -lpthread
clean:
	rm -rf $(B)
