cmake_minimum_required(VERSION 3.10)
project(memsearch CXX)
set(CMAKE_CXX_STANDARD 17)
add_library(memsearch SHARED memsearch.cpp)
