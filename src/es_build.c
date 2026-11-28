/*
 * es_build.c - 单编译单元（unity build）构建入口。
 *
 * 只用于编译：把各模块顺序 include 进来，一个 gcc 进程编完整个工具。
 * 相比逐文件编译，可省掉 6 次编译器启动与重复的预处理开销，
 * 发布构建 12s -> ~5s。调试单文件时用 `build.bat --split` 走原来的多文件编译。
 *
 * 注意：本文件不能被构建脚本的 src/*.c 通配再次单独编译，
 * 也不要把 .c 里的 static 助手函数写成跨文件重名（公共小工具放 es.h 的 inline）。
 */
#include "es_util.c"
#include "es_window.c"
#include "es_capture.c"
#include "es_image.c"
#include "es_record.c"
#include "es_main.c"
#include "stb_image_write.c"
