#include "../src/common.h"
#include "../src/net.h"
#include "../src/proxy.h"
#include "../src/selftest.h"
#include "../src/config.h"
#include <cstdio>

int main() { setvbuf(stdout, nullptr, _IONBF, 0);
    NetInit();
    LogInit();
    auto* p = new LocalProxy();
    std::string err;
    if (!p->start(&err)) { printf("start failed: %s\n", err.c_str()); return 1; }
    TestResult r2 = TestThroughProxy("www.pnas.org", 443, 22000);
    printf("pnas selftest ok=%d stage=%s ms=%d http=%d err=%s\n", r2.ok, r2.stage.c_str(), r2.ms, r2.http, r2.error.c_str());
    TestResult r1 = TestThroughProxy("github.com", 443, 22000);
    printf("github selftest ok=%d stage=%s ms=%d http=%d err=%s\n", r1.ok, r1.stage.c_str(), r1.ms, r1.http, r1.error.c_str());
    Sleep(500);
    auto s = p->stats();
    printf("stats total=%llu active=%llu acc=%llu pas=%llu failed=%llu up=%llu down=%llu\n",
           (unsigned long long)s.total, (unsigned long long)s.active, (unsigned long long)s.accelerated,
           (unsigned long long)s.passthrough, (unsigned long long)s.failed,
           (unsigned long long)s.bytesUp, (unsigned long long)s.bytesDown);
    for (auto& l : p->recent()) printf("  log: %s\n", l.msg.c_str());
    p->stop();
    printf("stopped\n");
    return 0;
}