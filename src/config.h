#pragma once
#include <string>
#include <vector>

namespace cfg {
constexpr const char* APP_VERSION = "2.1.0";
constexpr const char* PROXY_HOST = "127.0.0.1";
constexpr int PROXY_PORT = 17890;
constexpr int PROXY_TIMEOUT_PORT = 443;

constexpr int CACHE_TTL = 10 * 60 * 1000;
constexpr int FAIL_TTL = 30 * 1000;
constexpr int PROBE_TIMEOUT = 4000;
constexpr int PROBE_CONCURRENCY = 10;
constexpr int MAX_CANDIDATES = 12;
constexpr int OPTIMIZE_WAIT = 2200;
constexpr int CONNECT_DEADLINE = 18000;
constexpr int TEST_TIMEOUT = 22000;
constexpr int FALLBACK_WAIT = 5000;
constexpr int PROBE_GRACE = 400;
constexpr int BACKEND_CHECK_TIMEOUT = 2500;

constexpr int SPEED_MAX_BYTES = 1200000;
constexpr int SPEED_MAX_MS = 3500;
constexpr int SPEED_CONCURRENCY = 4;

const std::vector<std::string>& ProxySuffixes();
const std::vector<std::string>& AcademicSuffixes();
const std::vector<std::string>& LimitedDomains();
const std::vector<std::string>& CdnPool();
const std::vector<std::string>& CdnPoolFor();
const std::vector<std::string>& WarmHosts();
const std::vector<std::string>& AllSeedHosts();
const std::vector<std::string>& SeedsFor(const std::string& host);
const std::vector<std::string>& CertFamilyFor(const std::string& host);
bool StrictProbePath(const std::string& host, std::string* path);
bool IsSpeedHost(const std::string& host);

bool MatchList(const std::string& host, const std::vector<std::string>& list);
bool IsAcademic(const std::string& host);
bool IsOptimizedDomain(const std::string& host);
bool IsLimited(const std::string& host);
bool IsFamilyExcluded(const std::string& host);
bool IsCdnPoolHost(const std::string& host);

const char* SpeedProbePath(int index); // 0..2
} // namespace cfg
