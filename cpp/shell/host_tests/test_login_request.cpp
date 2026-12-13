// ============================================================================
// 测试目标
//   登录 HTTP 401 的线路判定：JmApi::IsLineFailure(path, result)。
//   它决定「这次失败要不要换域名重试」——回归缺陷是登录账号报 "http 401"：
//     * /login 收到 HTTP 401 时必须判定为线路级失败并换域名重试
//       （登录没有会话可失效，401 只能是边缘节点/线路问题）；
//     * 其它接口的 401 是「会话失效」，绝不能换域名（否则把用户踢下线）；
//     * 传输层失败（!ok）任何路径都算线路级失败；
//     * 其余 4xx/5xx 服务端已应答，一律不算。
//   函数是 static 纯函数，脱离网络层即可 100% 分支覆盖。
//
// 覆盖场景
//   正常：LOG-N01 正常 200 响应 / LOG-N02 /login + 401 判为线路失败 /
//         LOG-N03 传输失败判为线路失败 / LOG-N04 /login + 200 不判
//   边界：LOG-B01 /login + 403 不判 / LOG-B02 /login + 500 不判 /
//         LOG-B03 其它接口 + 401 不判（会话失效）
//   极端：LOG-E01 空路径 + 401 不判 / LOG-E02 空路径 + 传输失败仍判 /
//         LOG-E03 httpError=false 但状态码 401（畸形结果）不判 /
//         LOG-E04 状态码 0 的 HTTP 错误不判 / LOG-E05 超长路径 + 401 不判 /
//         LOG-E06 路径大小写不同（/LOGIN）不判
//
// 前置条件
//   * 无需网络、无需真实账号：IsLineFailure 是 static，只读 NetResult 的字段。
//   * 链接真实的 jm_api.cpp（与产品同一份实现），不是替身。
//
// 运行命令
//   cmake -S cpp/shell/host_tests -B cpp/shell/host_tests/build-win -G Ninja \
//         -DCMAKE_PREFIX_PATH=C:/Qt/6.12.0/mingw_64 \
//         -DCMAKE_C_COMPILER=C:/Qt/Tools/mingw1310_64/bin/gcc.exe \
//         -DCMAKE_CXX_COMPILER=C:/Qt/Tools/mingw1310_64/bin/g++.exe
//   ninja -C cpp/shell/host_tests/build-win test_login_request
//   cpp\shell\host_tests\build-win\test_login_request.exe
//   退出码 0 = 全 PASS；非 0 = 有 FAIL（失败项已打印到 stderr）
// ============================================================================
#include <QCoreApplication>
#include <QString>

#include <cstdio>

#include "../jm_api.h"
#include "../net_client.h"

static int g_fail = 0;
static int g_pass = 0;
static const char *g_case = "";

#define CHECK(cond)                                                                    \
    do {                                                                               \
        if (!(cond)) {                                                                 \
            std::fprintf(stderr, "FAIL [%s] %s:%d  %s\n", g_case, __FILE__, __LINE__,  \
                         #cond);                                                       \
            ++g_fail;                                                                  \
        } else {                                                                       \
            ++g_pass;                                                                  \
        }                                                                              \
    } while (0)

static NetResult Result(bool ok, bool httpError, int status)
{
    NetResult r;
    r.ok = ok;
    r.httpError = httpError;
    r.httpStatus = status;
    if (!ok)
        r.errorCode = QStringLiteral("ConnectErr");
    return r;
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);

    // ---------------------------------------------------------------- 正常
    g_case = "LOG-N01 正常 200 响应不算线路失败";
    CHECK(!JmApi::IsLineFailure(QStringLiteral("/login"), Result(true, false, 200)));

    g_case = "LOG-N02 /login + HTTP 401 判为线路失败（换域名重试）";
    CHECK(JmApi::IsLineFailure(QStringLiteral("/login"), Result(true, true, 401)));

    g_case = "LOG-N03 传输失败判为线路失败";
    CHECK(JmApi::IsLineFailure(QStringLiteral("/login"), Result(false, false, 0)));
    CHECK(JmApi::IsLineFailure(QStringLiteral("/favorite"), Result(false, false, 0)));
    CHECK(JmApi::IsLineFailure(QStringLiteral("/album"), Result(false, false, 0)));

    g_case = "LOG-N04 /login + 200 不判";
    CHECK(!JmApi::IsLineFailure(QStringLiteral("/login"), Result(true, false, 200)));

    // ---------------------------------------------------------------- 边界
    g_case = "LOG-B01 /login + 403 不判（风控/限流，服务端已应答）";
    CHECK(!JmApi::IsLineFailure(QStringLiteral("/login"), Result(true, true, 403)));

    g_case = "LOG-B02 /login + 500 不判";
    CHECK(!JmApi::IsLineFailure(QStringLiteral("/login"), Result(true, true, 500)));

    g_case = "LOG-B03 其它接口 + 401 不判（会话失效，不能换域名）";
    CHECK(!JmApi::IsLineFailure(QStringLiteral("/favorite"), Result(true, true, 401)));
    CHECK(!JmApi::IsLineFailure(QStringLiteral("/watch_list"), Result(true, true, 401)));
    CHECK(!JmApi::IsLineFailure(QStringLiteral("/forum"), Result(true, true, 401)));

    // ---------------------------------------------------------------- 极端
    g_case = "LOG-E01 空路径 + 401 不判";
    CHECK(!JmApi::IsLineFailure(QString(), Result(true, true, 401)));

    g_case = "LOG-E02 空路径 + 传输失败仍然判";
    CHECK(JmApi::IsLineFailure(QString(), Result(false, false, 0)));

    g_case = "LOG-E03 httpError=false 但状态码 401（畸形结果）不判";
    CHECK(!JmApi::IsLineFailure(QStringLiteral("/login"), Result(true, false, 401)));

    g_case = "LOG-E04 状态码 0 的 HTTP 错误不判";
    CHECK(!JmApi::IsLineFailure(QStringLiteral("/login"), Result(true, true, 0)));

    g_case = "LOG-E05 超长路径 + 401 不判";
    CHECK(!JmApi::IsLineFailure(QString(4096, QLatin1Char('a')),
                                 Result(true, true, 401)));

    g_case = "LOG-E06 路径大小写不同（/LOGIN）不判";
    CHECK(!JmApi::IsLineFailure(QStringLiteral("/LOGIN"), Result(true, true, 401)));

    // ------------------------------------------------- 会话 Cookie 判定
    g_case = "SES-N01 /login 不带会话（即使持有 AVS 且调用方允许）";
    CHECK(!JmApi::ShouldSendSession(QStringLiteral("/login"), true, true));

    g_case = "SES-N02 普通接口带会话";
    CHECK(JmApi::ShouldSendSession(QStringLiteral("/favorite"), true, true));
    CHECK(JmApi::ShouldSendSession(QStringLiteral("/album"), true, true));

    g_case = "SES-B01 没有 AVS 时不带";
    CHECK(!JmApi::ShouldSendSession(QStringLiteral("/favorite"), true, false));

    g_case = "SES-B02 调用方禁止带会话时不带";
    CHECK(!JmApi::ShouldSendSession(QStringLiteral("/favorite"), false, true));

    g_case = "SES-E01 空路径按普通接口处理";
    CHECK(JmApi::ShouldSendSession(QString(), true, true));

    g_case = "SES-E02 大小写不同的 /LOGIN 不算登录（不误伤）";
    CHECK(JmApi::ShouldSendSession(QStringLiteral("/LOGIN"), true, true));

    g_case = "SES-E03 /login 前面带多余路径段也不误判";
    CHECK(JmApi::ShouldSendSession(QStringLiteral("/v2/login"), true, true));

    std::printf("PASS %d / FAIL %d\n", g_pass, g_fail);
    return g_fail > 0 ? 1 : 0;
}
