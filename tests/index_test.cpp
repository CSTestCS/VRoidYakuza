// index_test chara.par: reads the large-archive index, then damaged versions of it.
#include <cstdio>
#include <fstream>
#include <iterator>
#include <random>
#include <sstream>
#define STB_IMAGE_IMPLEMENTATION
#include "../third_party/stb/stb_image.h"
#include "../src/par.h"
int main(int, char** v) { std::ifstream f(v[1], std::ios::binary); std::string d(std::istreambuf_iterator<char>(f), {}); d.resize(60000); std::mt19937 r(1); int ok = 0, err = 0;
    for (int i = 0; i < 4000; i++) { std::string q = d; if (i) for (int k = 0; k < 1 + i % 6; k++) q[r() % (i % 2 ? 1500 : 64)] = (char)r(); if (i % 9 == 8) q.resize(r() % q.size()); std::istringstream s(q); try { ParIndex x(s); x.folder("ngen/adv/c_cm_kiryu"); for (size_t j = 0; j < x.files.size() && j < 5; j++) x.read(s, j); ok++; } catch (std::exception&) { err++; } }
    printf("read %d, clean errors %d\n", ok, err); }
