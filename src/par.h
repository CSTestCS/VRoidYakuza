// PAR archive reading / rewriting, SLLZ decompression.
#pragma once
#include "base.h"
#include <istream>
struct ParFile { std::string name; bool compressed; u32 size, stored; u64 offset; u32 attr; u8 stamp[8]; Bytes repl; bool replaced = false; };
struct ParDir { std::string name; u32 f[8]; };   // f: folderCount, firstFolder, fileCount, firstFile, attributes, 3 unused
struct Par {
    Bytes raw; bool be = false;
    std::vector<ParDir> dirs; std::vector<ParFile> files;
    static bool looksLikePar(const Bytes&);
    explicit Par(Bytes data);
    Bytes read(size_t i) const;
    int find(const std::string& name) const;     // case-insensitive, -1 if absent
    void replace(size_t i, Bytes data);
    void add(const std::string& name, Bytes data, int nextTo);  // sorted into the folder holding file `nextTo`
    Bytes write() const;
};
// Reads single files out of a large archive on disk without loading all of it.
struct ParIndex {
    std::vector<ParDir> dirs; std::vector<ParFile> files; std::vector<std::string> paths;     // paths: lower-case folder path of each dir
    explicit ParIndex(std::istream& in);
    int folder(const std::string& path) const;   // lower case, '/' separated; -1 if absent
    Bytes read(std::istream& in, size_t file) const;
};
Bytes sllz(const u8* p, size_t n);
