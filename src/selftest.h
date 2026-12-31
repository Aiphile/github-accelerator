#pragma once
#include "common.h"

struct TestResult {
    bool ok = false;
    int ms = 0;
    std::string stage;
    int http = 0;
    std::string error;
};

TestResult TestThroughProxy(const std::string& host = "github.com", int port = 443, int timeoutMs = 22000);