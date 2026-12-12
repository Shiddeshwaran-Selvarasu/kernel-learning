cmake_minimum_required(VERSION 3.15)
project(ioctl_helper C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

add_executable(ioctl_helper ioctl_helper.c)

target_include_directories(ioctl_helper PRIVATE include)

target_link_options(ioctl_helper PRIVATE -static)