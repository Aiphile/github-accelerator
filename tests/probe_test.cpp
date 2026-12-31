#include "../src/common.h"
#include "../src/net.h"
#include "../src/resolver.h"
#include "../src/config.h"
#include <cstdio>

int main(int argc, char** argv) {
    NetInit();
    LogInit();
    printf("DoH ali github.com:\n");
    auto ips = DohQuery("github.com", 0);
    for (auto& ip : ips) printf("  %s\n", ip.c_str());
    auto ips2 = DohQuery("github.com", 1);
    printf("DoH tencent: %d\n", (int)ips2.size());
    int ms = -1; std::string err;
    bool ok = ProbeCandidateIp("20.205.243.166", "github.com", 4000, &ms, &err);
    printf("probe 20.205.243.166 github.com -> %d ms=%d err=%s\n", ok, ms, err.c_str());
    ok = ProbeCandidateIp("140.82.112.3", "github.com", 4000, &ms, &err);
    printf("probe 140.82.112.3 -> %d ms=%d err=%s\n", ok, ms, err.c_str());
    ok = ProbeCandidateIp("185.199.110.133", "raw.githubusercontent.com", 4000, &ms, &err);
    printf("probe raw 185.199.110.133 -> %d ms=%d err=%s\n", ok, ms, err.c_str());
    Resolver r;
    auto job = r.pickAsync("github.com");
    r.waitJob(job, 20000);
    auto e = r.jobEntry(job);
    printf("resolver github.com ok=%d ip=%s ms=%d cand=%d fb=%d reason=%s\n", e.ok, e.ip.c_str(), e.ms, (int)e.candidates.size(), (int)e.fallbacks.size(), e.reason.c_str());
    auto job2 = r.pickAsync("www.pnas.org");
    r.waitJob(job2, 20000);
    auto e2 = r.jobEntry(job2);
    printf("resolver pnas ok=%d ip=%s ms=%d cand=%d\n", e2.ok, e2.ip.c_str(), e2.ms, (int)e2.candidates.size());
    return 0;
}