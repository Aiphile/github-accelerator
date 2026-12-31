#include "config.h"
#include "common.h"

namespace cfg {

bool MatchList(const std::string& host, const std::vector<std::string>& list) {
    std::string h = StripTrailingDot(host);
    for (const auto& s : list) {
        if (h == s) return true;
        if (h.size() > s.size() + 1 && h.compare(h.size() - s.size() - 1, s.size() + 1, "." + s) == 0) return true;
    }
    return false;
}

const std::vector<std::string>& ProxySuffixes() {
    static const std::vector<std::string> v = {
        "github.com", "githubusercontent.com", "githubassets.com", "github.io", "github.dev",
        "githubapp.com", "github.com.cnpmjs.org", "ghcr.io", "git-lfs.github.com"
    };
    return v;
}

const std::vector<std::string>& AcademicSuffixes() {
    static const std::vector<std::string> v = {
        "biorxiv.org", "medrxiv.org", "doaj.org", "core.ac.uk", "openalex.org",
        "frontiersin.org", "plos.org", "tandfonline.com", "dl.acm.org", "pnas.org",
        "cambridge.org", "nejm.org", "bmj.com", "ascelibrary.org", "proquest.com",
        "crossref.org",
        "usda.gov", "usda.library.cornell.edu",
        "worldbank.org", "fao.org", "bis.org", "indexmundi.com"
    };
    return v;
}

const std::vector<std::string>& LimitedDomains() {
    static const std::vector<std::string> v = {"raw.githubusercontent.com", "gist.github.com"};
    return v;
}

const std::vector<std::string>& CdnPool() {
    static const std::vector<std::string> v = {
        "104.24.0.1", "104.17.0.1", "104.19.0.1", "104.16.0.1",
        "162.159.0.1", "188.114.97.1", "172.67.0.1", "104.18.0.1"
    };
    return v;
}

const std::vector<std::string>& CdnPoolFor() {
    static const std::vector<std::string> v = {
        "biorxiv.org", "medrxiv.org", "doaj.org", "core.ac.uk", "openalex.org",
        "frontiersin.org", "plos.org", "tandfonline.com", "dl.acm.org", "pnas.org",
        "cambridge.org", "nejm.org", "bmj.com", "ascelibrary.org", "proquest.com", "crossref.org"
    };
    return v;
}

const std::vector<std::string>& WarmHosts() {
    static const std::vector<std::string> v = {
        "api.github.com", "codeload.github.com",
        "www.pnas.org", "www.biorxiv.org", "dl.acm.org", "www.cambridge.org",
        "www.nejm.org", "www.tandfonline.com", "www.frontiersin.org", "core.ac.uk",
        "www.ers.usda.gov", "www.nass.usda.gov", "quickstats.nass.usda.gov", "apps.fas.usda.gov"
    };
    return v;
}

const std::vector<std::string>& SeedsFor(const std::string& host) {
    static const std::vector<std::string> empty;
    static const std::vector<std::string> gh = {"20.205.243.166", "140.82.112.3", "140.82.121.3", "140.82.114.4", "20.247.166.64", "4.237.22.38"};
    static const std::vector<std::string> api = {"20.205.243.168", "140.82.113.6"};
    static const std::vector<std::string> codeload = {"20.247.166.65", "20.205.243.165"};
    static const std::vector<std::string> objects = {"185.199.110.133", "185.199.111.133", "185.199.109.133"};
    static const std::vector<std::string> gistc = {"185.199.110.133", "185.199.111.133"};
    static const std::vector<std::string> gist = {"20.247.166.64", "20.205.243.166"};
    static const std::vector<std::string> nass = {"20.140.48.70"};
    if (host == "github.com") return gh;
    if (host == "api.github.com") return api;
    if (host == "codeload.github.com") return codeload;
    if (host == "objects.githubusercontent.com") return objects;
    if (host == "gist.githubusercontent.com") return gistc;
    if (host == "gist.github.com") return gist;
    if (host == "avatars.githubusercontent.com" || host == "camo.githubusercontent.com" || host == "github.githubassets.com") return gistc;
    if (host == "www.nass.usda.gov") return nass;
    return empty;
}

const std::vector<std::string>& AllSeedHosts() {
    static const std::vector<std::string> v = {
        "github.com", "api.github.com", "codeload.github.com", "objects.githubusercontent.com",
        "gist.githubusercontent.com", "gist.github.com", "avatars.githubusercontent.com",
        "camo.githubusercontent.com", "github.githubassets.com", "www.nass.usda.gov"
    };
    return v;
}

bool IsFamilyExcluded(const std::string& host) {
    static const std::vector<std::string> ex = {
        "api.github.com", "codeload.github.com", "gist.github.com", "alive.github.com", "uploads.github.com", "api.github.io"
    };
    return MatchList(host, ex);
}

const std::vector<std::string>& CertFamilyFor(const std::string& host) {
    static const std::vector<std::string> empty;
    static const std::vector<std::string> gh = {"20.205.243.166", "140.82.112.3", "140.82.121.3", "140.82.114.4", "20.247.166.64", "4.237.22.38"};
    static const std::vector<std::string> ghc = {"185.199.110.133", "185.199.111.133", "185.199.109.133"};
    if (IsFamilyExcluded(host)) return empty;
    std::string h = StripTrailingDot(host);
    if (h == "github.com" || EndsWith(h, ".github.com")) return gh;
    if (h == "githubusercontent.com" || EndsWith(h, ".githubusercontent.com")) return ghc;
    return empty;
}

bool StrictProbePath(const std::string& host, std::string* path) {
    if (host == "github.com") { if (path) *path = "/"; return true; }
    if (host == "api.github.com") { if (path) *path = "/"; return true; }
    if (host == "codeload.github.com") { if (path) *path = "/octocat/Hello-World/zip/refs/heads/master"; return true; }
    return false;
}

const char* SpeedProbePath(int index) {
    static const char* paths[3] = {
        "/lodash/lodash/zip/refs/heads/main",
        "/axios/axios/zip/refs/heads/main",
        "/d3/d3/zip/refs/heads/main"
    };
    return (index >= 0 && index < 3) ? paths[index] : paths[0];
}

bool IsSpeedHost(const std::string& host) {
    std::string h = ToLower(StripTrailingDot(host));
    return h == "codeload.github.com" || EndsWith(h, ".codeload.github.com");
}
bool IsAcademic(const std::string& host) { return MatchList(host, AcademicSuffixes()); }
bool IsOptimizedDomain(const std::string& host) {
    return MatchList(host, ProxySuffixes()) || MatchList(host, AcademicSuffixes());
}
bool IsLimited(const std::string& host) { return MatchList(host, LimitedDomains()); }
bool IsCdnPoolHost(const std::string& host) { return MatchList(host, CdnPoolFor()); }

} // namespace cfg
