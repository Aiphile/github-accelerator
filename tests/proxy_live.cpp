#include "../src/common.h"
#include "../src/net.h"
#include "../src/proxy.h"
#include <cstdio>
int main(int argc, char** argv) {
    NetInit(); LogInit();
    int secs = argc > 1 ? atoi(argv[1]) : 45;
    LocalProxy* p = new LocalProxy();
    std::string err;
    if (!p->start(&err)) { printf("fail %s\n", err.c_str()); return 1; }
    printf("READY\n"); fflush(stdout);
    for (int i = 0; i < secs * 4; i++) Sleep(250);
    p->stop();
    return 0;
}