# File   : CMakeLists.txt
# Author : Daniel Fridman (Schermaiolo)

cmake_minimum_required(VERSION 3.16)

# Native ESP-IDF application; all board/engine adaptation lives in components/.
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(cyd_doom_idf)
