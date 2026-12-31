#include "../src/common.h"
#include "../src/net.h"
#include "../src/proxy.h"
#include <cstdio>
int main() {
    NetInit(); LogInit();
    LocalProxy p; std::string err;
    if (!p.start(&err)) { printf("fail %s\n", err.c_str()); return 1; }
    printf("READY\n"); fflush(stdout);
    Sleep(30000);
    p.stop();
    return 0;
}