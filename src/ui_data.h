#pragma once
#include <string>
#include <vector>

namespace uid {

struct HostLabel { const char* host; const char* label; };
inline const std::vector<HostLabel>& HostLabels() {
    static const std::vector<HostLabel> v = {
        {"github.com", "GitHub 主站"},
        {"api.github.com", "GitHub API"},
        {"codeload.github.com", "源码包下载"},
        {"release-assets.githubusercontent.com", "Release 附件下载"},
        {"objects.githubusercontent.com", "Release 下载"},
        {"gist.github.com", "Gist"},
        {"raw.githubusercontent.com", "raw 文件"},
        {"avatars.githubusercontent.com", "头像"},
        {"camo.githubusercontent.com", "图片代理"},
        {"github.githubassets.com", "静态资源"},
        {"gist.githubusercontent.com", "Gist 内容"},
        {"www.pnas.org", "PNAS"},
        {"www.biorxiv.org", "bioRxiv"},
        {"www.medrxiv.org", "medRxiv"},
        {"www.frontiersin.org", "Frontiers"},
        {"journals.plos.org", "PLOS"},
        {"www.doaj.org", "DOAJ 期刊目录"},
        {"core.ac.uk", "CORE 论文库"},
        {"openalex.org", "OpenAlex"},
        {"api.crossref.org", "Crossref API"},
        {"www.cambridge.org", "剑桥学术"},
        {"www.nejm.org", "NEJM 医学"},
        {"www.bmj.com", "BMJ"},
        {"dl.acm.org", "ACM 数字图书馆"},
        {"www.tandfonline.com", "Taylor & Francis"},
        {"www.ascelibrary.org", "ASCE 土木"},
        {"www.proquest.com", "ProQuest"},
        {"www.usda.gov", "USDA 总部"},
        {"www.ers.usda.gov", "ERS 经济研究局"},
        {"www.nass.usda.gov", "NASS 农业统计"},
        {"quickstats.nass.usda.gov", "Quick Stats 数据库"},
        {"www.fas.usda.gov", "FAS 海外农业局"},
        {"apps.fas.usda.gov", "FAS 出口销售"},
        {"ipad.fas.usda.gov", "IPAD 生产展望"},
        {"esmis.nal.usda.gov", "USDA 报告总库 ESMIS"},
        {"usda.gov", "USDA 报告"},
        {"data.worldbank.org", "世界银行数据"},
        {"www.worldbank.org", "世界银行"},
        {"www.fao.org", "FAO 粮农组织"},
        {"www.bis.org", "BIS 国际清算"},
        {"www.indexmundi.com", "IndexMundi 商品"},
    };
    return v;
}

inline std::string HostLabel(const std::string& host) {
    for (const auto& h : HostLabels()) if (host == h.host) return h.label;
    return "";
}

inline std::string StageLabel(const std::string& stage) {
    static const std::vector<std::pair<std::string, std::string>> m = {
        {"CONNECT_TIMEOUT", "建立隧道"}, {"TLS_TIMEOUT", "TLS 握手"}, {"TLS_ERROR", "TLS 握手"},
        {"CERT_INVALID", "证书校验"}, {"HTTP_TIMEOUT", "等待站点响应"}, {"BAD_RESPONSE", "隧道应答"},
        {"BAD_STATUS", "站点响应"}, {"ECONNRESET", "网络连接被重置"}, {"ECONNREFUSED", "本地代理拒绝连接"},
        {"ETIMEDOUT", "网络超时"}, {"ENOTFOUND", "域名解析"}, {"TEST_ERROR", "检测程序"},
        {"TEST_TIMEOUT", "整体检测超时"}, {"UNREACHABLE", "建立隧道"},
    };
    if (stage.empty()) return "未知环节";
    for (const auto& kv : m) if (kv.first == stage) return kv.second;
    if (stage.rfind("HTTP/1.", 0) == 0) {
        size_t sp = stage.find(' ');
        if (sp != std::string::npos) {
            int code = atoi(stage.c_str() + sp + 1);
            if (code == 502 || code == 503 || code == 504) return "代理网关 " + std::to_string(code);
            if (code > 0) return "站点返回 " + std::to_string(code);
        }
    }
    return stage;
}

struct ResItem { const char* name; const char* tag; const char* url; const char* desc; };
struct ResTab { const char* key; const char* title; std::vector<ResItem> items; };

inline const std::vector<ResTab>& ResTabs() {
    static const std::vector<ResTab> tabs = {
        {"open", "全文获取", {
            {"国家哲学社会科学文献中心", "免费", "https://www.ncpssd.org", "注册即用，中文社科期刊全文 + 部分外文资源，国内直连 66ms"},
            {"CORE 开放论文库", "已加速", "https://core.ac.uk", "聚合全球开放获取论文全文，覆盖 2 亿+ 篇"},
            {"DOAJ 开放期刊目录", "已加速", "https://www.doaj.org", "纯开放获取期刊检索，收录约 2 万种期刊"},
            {"arXiv 预印本", "直连良好", "https://arxiv.org", "数理、计算机、生物预印本，本机实测 189ms"},
            {"PubMed 生物医学", "直连良好", "https://pubmed.ncbi.nlm.nih.gov", "摘要免费全文链接，本机实测 110ms"},
            {"bioRxiv / medRxiv", "已加速", "https://www.biorxiv.org", "生物学与临床医学预印本，原本 1.7s 已优化"},
        }},
        {"gh", "GitHub", {
            {"GitHub 主站", "已加速", "https://github.com", "代码托管、Issue、Pull Request，GitHub 全站入口"},
            {"GitHub Docs", "已加速", "https://docs.github.com", "官方文档：Actions、Pages、API、Copilot"},
            {"GitHub REST API", "已加速", "https://docs.github.com/zh/rest", "接口文档与调试入口，按资源查端点"},
            {"GitHub Trending", "已加速", "https://github.com/trending", "当日热门仓库与开发者动态，点开即看"},
        }},
        {"org", "机构权限", {
            {"CARSI 校外访问", "推荐", "https://www.carsi.edu.cn", "高校师生用校园账号在校外直接访问学校订阅的数据库，无需 VPN"},
            {"中国国家图书馆", "读者卡", "https://www.nlc.cn", "办理读者卡后可远程访问部分外文数据库与电子期刊"},
            {"中国知网", "需订阅", "https://www.cnki.net", "中文文献主力库，多数高校已购机构权限"},
            {"万方数据", "需订阅", "https://www.wanfangdata.com.cn", "学位论文与期刊，与知网互补"},
        }},
        {"usda", "期货 · 农业", {
            {"USDA 报告总库 ESMIS", "已加速", "https://esmis.nal.usda.gov/", "找不到报告就进这里：全部 USDA 报告按日期归档，原 Cornell 存档已并入"},
            {"WASDE 供需报告", "已加速", "https://www.usda.gov/oce/commodity/wasde", "每月 10–12 日 12:00 ET 发布，同页取 PDF / Excel / XML"},
            {"NASS 报告目录（按发布日）", "已加速", "https://www.nass.usda.gov/publications/reports-by-release-day", "作物产量、库存、面积、进度全在这张表里，按报告名首字母查"},
            {"发布日历（哪天出什么）", "已加速", "https://www.nass.usda.gov/data-and-statistics/calendar/release-calendar", "本月排期与历史月份，标注 ET 发布时间（北京时间 = ET + 13 小时，夏令时 +12）"},
            {"Quick Stats 数据库", "已加速", "https://quickstats.nass.usda.gov/", "要数字不要 PDF 时用这个，按州/作物/年份直接出表"},
            {"PSD 全球供需平衡表", "已加速", "https://apps.fas.usda.gov/psdonline/app/index.html", "国别产量 / 消费 / 库存 / 贸易，可导 CSV，做平衡表推演的主力"},
            {"出口销售周报查询", "已加速", "https://apps.fas.usda.gov/esrqs/#/reports", "每周四 08:30 ET 更新，大豆玉米小麦分国别签约与装船"},
            {"Barchart 行情", "直连良好", "https://www.barchart.com/futures", "CBOT 农产品报价与图表，报告发布瞬间看反应比翻 PDF 快"},
        }},
        {"find", "检索发现", {
            {"百度学术", "免费", "https://xueshu.baidu.com", "中文文献检索入口，可跨库找免费全文链接"},
            {"OpenAlex", "已加速", "https://openalex.org", "开放学术知识图谱，2.5 亿条记录，可查引用关系"},
            {"Crossref", "已加速", "https://www.crossref.org", "DOI 元数据权威源，查期刊、卷期、引用格式"},
            {"中国大百科全书", "免费", "https://www.zgbk.com", "权威百科，做事实核查与概念定义的首选"},
        }},
    };
    return tabs;
}

struct HelpItem { const char* title; const char* body; };
inline const std::vector<HelpItem>& HelpItems() {
    static const std::vector<HelpItem> v = {
        {"工作原理：只挑最快的 IP，看不到也不解密流量",
         "通过 DoH 获取目标域名的真实 IP，并发 TLS 握手测速后选出延迟最低的节点，再以 HTTP CONNECT 隧道方式直连。TLS 由浏览器与站点端到端完成，本工具不安装根证书，也不解密任何流量。"},
        {"已知限制：raw.githubusercontent.com 无法加速",
         "该域名在当前网络下按 SNI 被定向阻断，换任何 IP 都会在 TLS 握手阶段被重置，属链路层限制，非本工具可解。访问 raw 文件请改用 CDN 镜像：https://cdn.jsdelivr.net/gh/用户/仓库@分支/路径 。"},
        {"能加速什么，不能加速什么",
         "本工具做的是「在多个 IP 中挑最快的那个」，前提是该域名本身可连通、只是连接质量差。\n能加速：GitHub 全站（主站 / API / 源码包 / Release）；16 个实测偏慢的文献站点（bioRxiv、medRxiv、Frontiers、PLOS、DOAJ、CORE、OpenAlex、Crossref、PNAS、ACM DL、Taylor & Francis、剑桥、NEJM、BMJ、ASCE、ProQuest）；USDA 系报告站（WASDE、NASS、Quick Stats、ERS、FAS）。\n不能加速：Google、维基百科、YouTube、Semantic Scholar、HuggingFace、CME 芝商所等——这些域名在当前网络下 DNS 即被污染、TLS 握手被重置，换任何 IP 都无效。本工具不改变网络的连通性边界，也不做任何翻墙用途。"},
        {"不影响其他网站",
         "仅 GitHub 与上列文献站点走优选通道，其余流量按系统 DNS 原样透传。\n若开启后其他网站异常，点右上角「网络急救」或直接退出程序（点 ×、Alt+F4 或托盘右键 →「退出程序」），程序会自动还原代理设置。"},
        {"浏览器没反应？",
         "资源导航里的链接会在加速器独立窗口中打开，强制走本地加速通道，不依赖外部浏览器是否刷新了系统代理。直接在自己常用的浏览器里访问仍无效时，可完全退出该浏览器后重开；本版本开启/关闭加速时会通知系统刷新代理设置。"},
        {"点 × / Alt+F4 = 完全退出；最小化 = 缩到任务栏",
         "点右上角 × 或按 Alt+F4 会完全退出程序，并自动还原系统代理与 Git 配置（与「托盘右键 → 退出程序」相同）。\n窗口最小化只是普通缩到任务栏，加速继续运行；「收进托盘」则把主界面隐藏到右下角通知区域，加速仍继续。\n桌面悬浮球默认显示：绿色「加速中」/ 蓝色「检测中」/ 橙色「已暂停」/ 灰色「未连接」；左键点击唤回主界面，按住可拖动并记住位置，右键可隐藏悬浮球或退出程序。\n要重新打开界面：双击托盘图标、单击悬浮球，或再双击一次桌面快捷方式。\n除非在任务管理器里强制结束进程，否则不会留下残留；真残留了，手动关闭「设置 → 网络和 Internet → 代理 → 使用代理服务器」即可恢复，重新打开程序也会自动修复。"},
    };
    return v;
}

struct TourStep { const char* title; const char* desc; const char* note; };
inline const std::vector<TourStep>& TourSteps() {
    static const std::vector<TourStep> v = {
        {"打开就自检，之后手动测",
         "启动时自动验证一次 GitHub 与学术站点，结果显示在顶部；运行中不再自动复测。要复测时点「重新检测」。",
         "绿色为连通良好，黄色偏慢，红色未连通。"},
        {"节点优选：挑最快的线路",
         "节点按延迟从低到高排列；「源码包下载」按实测下载速度选节点，显示的是速度。可按 GitHub / 学术 / 农业数据筛选。点任意节点复制域名；线路变化时点「重新测速」。",
         "绿点表示优选成功；橙点表示已降级直连。"},
        {"两个开关，按需打开",
         "「Git 代理」让 git clone 走加速；「开机自启」让软件在登录后自动加速。上方四个数字是连接数、流量与加速占比。",
         "开关改动即时生效；开机自启默认关闭。"},
        {"全网上不了，点「网络急救」",
         "如果所有网站都提示代理错误，点右上角「网络急救」清除失效代理即可恢复，不用重开再退出。",
         "只有 GitHub 打不开、其他站正常时，通常是 GitHub 主站链路问题，不是代理残留。"},
        {"桌面悬浮球：状态一眼可见，点一下回界面",
         "启动后屏幕右侧会出现桌面悬浮球：绿/蓝/橙/灰分别表示加速中/检测中/已暂停/未连接。单击唤回主界面，按住可拖动；点 × 或 Alt+F4 会完全退出并还原网络，最小化只是缩到任务栏。",
         "悬浮球可在顶栏或托盘菜单隐藏/显示；收进托盘后仍会继续加速。"},
    };
    return v;
}

} // namespace uid