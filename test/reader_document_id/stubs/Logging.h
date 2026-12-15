#pragma once
#include "Trace.h"
#define LOG_DBG(tag, ...) document_test::log(tag, __VA_ARGS__)
#define LOG_ERR(tag, ...) document_test::log(tag, __VA_ARGS__)
