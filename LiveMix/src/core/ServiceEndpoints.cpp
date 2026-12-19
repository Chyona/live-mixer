// 文件作用：内置服务地址的实现（剪映小助手）。
#include "ServiceEndpoints.h"

namespace ServiceEndpoints {

QString capCutMateBaseUrl()
{
    return QStringLiteral("https://capcut-mate.jcaigc.cn");
}

QString capCutMateApiPrefix()
{
    return QStringLiteral("/openapi/capcut-mate/v1");
}

QUrl capCutMateUrl(const QString &endpoint)
{
    QString path = capCutMateApiPrefix();
    if (!path.endsWith(QLatin1Char('/'))) {
        path += QLatin1Char('/');
    }
    QUrl url(capCutMateBaseUrl());
    url.setPath(path + endpoint);
    return url;
}

QString assetsApiPrefix()
{
    return QStringLiteral("/openapi/assets/v1");
}

QString gogoshineBaseUrl()
{
    const QString overrideUrl = qEnvironmentVariable("LIVEMIX_BACKEND_URL").trimmed();
    QString base = overrideUrl.isEmpty() ? QStringLiteral("https://gogoshine.com")
                                         : overrideUrl;
    while (base.endsWith(QLatin1Char('/'))) {
        base.chop(1);
    }
    return base;
}

QUrl backendApiUrl(const QString &path)
{
    QString suffix = path;
    if (!suffix.startsWith(QLatin1Char('/'))) {
        suffix.prepend(QLatin1Char('/'));
    }
    return QUrl(gogoshineBaseUrl() + suffix);
}

} // namespace ServiceEndpoints
