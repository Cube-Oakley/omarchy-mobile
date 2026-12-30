// SPDX-License-Identifier: MIT
// Omarchy Mobile's browser: Chromium's engine through Qt WebEngine, with a
// phone interface in QML (Browser.qml). Quickshell cannot host WebEngine
// (it must be initialized before the application object exists), so this
// small program does that and gives the QML what Quickshell would:
// - the Omarchy theme (palette.json, which the shell keeps current);
// - the shell's back gesture (the stamp it writes in the runtime directory,
//   acted on only while this window has the focus);
// - the on-screen keyboard (omarchy-mobile-keyboard show|hide);
// - one persistent profile: cookies and cache kept, a phone's user agent,
//   downloads to ~/Downloads, and a content blocker fed by a domain list
//   (~/.local/share/omarchy-mobile/browser/blocklist.txt, hosts or plain
//   domains; empty without one);
// - web apps: a site added to the home screen gets a desktop entry that
//   starts `--app URL`, a window of its own without the browser's bar, with
//   its own profile and app ID (omarchy-mobile-webapp-SITE);
// - one process each for the browser and every web app: a second start
//   hands its address to the running one over a local socket and exits,
//   and the running one asks the shell to bring its window forward;
// - what its pages play, as an MPRIS player on the session bus (Media).
// Usage: omarchy-mobile-browser [URL] | --app URL
#include <QColor>
#include <QDBusAbstractAdaptor>
#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusReply>
#include <QDateTime>
#include <QElapsedTimer>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QSharedPointer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QGuiApplication>
#include <QImage>
#include <QLocale>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QPainter>
#include <QProcess>
#include <QQuickWindow>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QReadWriteLock>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>
#include <QStyleHints>
#include <QTimer>
#include <QPointer>
#include <QUrl>
#include <QWebEngineClientHints>
#include <QWebEngineNotification>
#include <QWebEngineUrlRequestInterceptor>
#include <QtWebEngineQuick/QQuickWebEngineProfile>
#include <QtWebEngineQuick/qtwebenginequickglobal.h>
#include <atomic>
#include <cmath>
#include <fcntl.h>
#include <unistd.h>

static QString home() { return QDir::homePath(); }

static QString runtimeDir()
{
    const QString dir = qEnvironmentVariable("XDG_RUNTIME_DIR");
    return dir.isEmpty() ? QStringLiteral("/tmp") : dir;
}

static QString stateDir()
{
    const QString dir = qEnvironmentVariable("XDG_STATE_HOME");
    return (dir.isEmpty() ? home() + "/.local/state" : dir) + "/omarchy-mobile";
}

static QString cacheDir()
{
    const QString dir = qEnvironmentVariable("XDG_CACHE_HOME");
    return dir.isEmpty() ? home() + "/.cache" : dir;
}

static QString dataDir()
{
    const QString dir = qEnvironmentVariable("XDG_DATA_HOME");
    return (dir.isEmpty() ? home() + "/.local/share" : dir) + "/omarchy-mobile/browser";
}

// A web app's name in IDs and file names: its host, without www, in
// lower-case letters, digits and dashes.
static QString siteSlug(const QUrl &url)
{
    QString host = url.host().toLower();
    if (host.startsWith(QStringLiteral("www.")))
        host = host.mid(4);
    host.replace(QRegularExpression(QStringLiteral("[^a-z0-9]+")), QStringLiteral("-"));
    host.remove(QRegularExpression(QStringLiteral("^-+|-+$")));
    return host;
}

static QString applicationsDir()
{
    const QString dir = qEnvironmentVariable("XDG_DATA_HOME");
    return (dir.isEmpty() ? home() + "/.local/share" : dir) + "/applications";
}

static QString webAppIcons()
{
    const QString dir = qEnvironmentVariable("XDG_DATA_HOME");
    return (dir.isEmpty() ? home() + "/.local/share" : dir) + "/omarchy-mobile/webapps";
}

// The user agents name the engine's own Chrome version, in the reduced form
// Chrome sends, so they agree with the client hints and navigator.platform:
// sites' bot checks compare them. X's sign-in silently refused a browser
// whose agent said Android Chrome 134 while its hints said desktop Linux
// Chromium 140 and its language "en-POSIX" (October 19).
static QString chromeMajor()
{
    return QString::fromLatin1(qWebEngineChromiumVersion()).section('.', 0, 0);
}
static const QByteArray desktopAgent = QStringLiteral(
    "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/%1.0.0.0 Safari/537.36")
    .arg(chromeMajor()).toLatin1();
static const QString mobileAgent = QStringLiteral(
    "Mozilla/5.0 (Linux; Android 10; K) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/%1.0.0.0 Mobile Safari/537.36")
    .arg(chromeMajor());
// Web apps that present themselves as a desktop browser whatever their
// launcher says. X: on this engine the desktop identity is wholly
// consistent (a Chromium on ARM Linux reports exactly these values), the
// phone one cannot be (navigator.platform stays "Linux x86_64"), and its
// layout follows the window's width either way.
static const QStringList desktopApps = {QStringLiteral("x-com")};

// Every request passes here. Requests to listed domains (and their
// subdomains) are not made: a page the user opened is always loaded, only
// what it pulls in is blocked. Pages of sites asked for "desktop" get a
// desktop browser's user agent (the profile's is a phone's).
class Blocker : public QWebEngineUrlRequestInterceptor
{
public:
    explicit Blocker(QObject *parent) : QWebEngineUrlRequestInterceptor(parent)
    {
        QFile file(dataDir() + "/blocklist.txt");
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
            return;
        while (!file.atEnd()) {
            QString line = QString::fromUtf8(file.readLine()).trimmed();
            if (line.isEmpty() || line.startsWith('#') || line.startsWith('!'))
                continue;
            const QStringList parts = line.split(QRegularExpression(QStringLiteral("\\s+")));
            QString domain = parts.size() > 1 ? parts.at(1) : parts.at(0);  // hosts: "0.0.0.0 domain"
            if (domain.startsWith(QStringLiteral("||")))                      // Adblock: "||domain^"
                domain = domain.mid(2).section('^', 0, 0);
            if (domain.contains('.') && domain != QStringLiteral("localhost"))
                domains.insert(domain.toLower());
        }
    }
    void interceptRequest(QWebEngineUrlRequestInfo &info) override
    {
        {
            QReadLocker lock(&desktopLock);
            if (!desktop.isEmpty() && desktop.contains(info.firstPartyUrl().host().toLower()))
                info.setHttpHeader("User-Agent", desktopAgent);
        }
        if (domains.isEmpty() || info.resourceType() == QWebEngineUrlRequestInfo::ResourceTypeMainFrame)
            return;
        QString host = info.requestUrl().host().toLower();
        while (!host.isEmpty()) {
            if (domains.contains(host)) {
                info.block(true);
                blocked++;
                return;
            }
            const int dot = host.indexOf('.');
            if (dot < 0)
                break;
            host = host.mid(dot + 1);
        }
    }
    int count() const { return blocked.load(); }
    int size() const { return domains.size(); }
    void setDesktop(const QString &host, bool on)
    {
        QWriteLocker lock(&desktopLock);
        if (on)
            desktop.insert(host.toLower());
        else
            desktop.remove(host.toLower());
    }
    bool isDesktop(const QString &host)
    {
        QReadLocker lock(&desktopLock);
        return desktop.contains(host.toLower());
    }

private:
    QSet<QString> domains;   // read-only after loading: safe on the IO thread
    QSet<QString> desktop;   // sites in desktop mode, under desktopLock
    QReadWriteLock desktopLock;
    std::atomic<int> blocked{0};
};

class Host : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantMap theme READ theme NOTIFY themeChanged)
    Q_PROPERTY(QString startUrl READ startUrl CONSTANT)
    Q_PROPERTY(QObject *profile READ profile CONSTANT)
    Q_PROPERTY(QString downloads READ downloads CONSTANT)
    Q_PROPERTY(int blockedCount READ blockedCount NOTIFY blockedChanged)
    Q_PROPERTY(int blocklistSize READ blocklistSize CONSTANT)
    Q_PROPERTY(bool appMode READ appMode CONSTANT)
    Q_PROPERTY(QVariantList siteThemes READ siteThemes CONSTANT)
    // Whether the window is on screen: on a workspace Hyprland shows
    // (followed through its event socket), exposed to Qt, and the display
    // on (with the display off or in the always-on display the window stays
    // exposed, so the screen's state comes from omarchy-mobile-display's
    // runtime file). Browser.qml hides the pages when not shown, so Chromium
    // treats them as background tabs (paused videos, throttled timers, no
    // frames). Hiding waits 1.5 s, so a quick switch away and back costs
    // nothing. (Qt's exposure alone missed a window parked while its page
    // drew straight to the compositor: Qt's window, waiting on no frame,
    // stayed exposed, and parked X and the test dashboard ran Chromium's frame clock at
    // 120 Hz, October 21.)
    Q_PROPERTY(bool shown READ shown NOTIFY shownChanged)

public:
    Host(const QString &start, const QString &app, const QString &id, QObject *parent)
        : QObject(parent), start(start), app(app), id(id)
    {
        // A web app keeps its own cookies and cache: two processes never
        // share a profile's files.
        webProfile = new QQuickWebEngineProfile(app.isEmpty() ? QStringLiteral("omarchy-mobile")
                                                              : QStringLiteral("webapp-") + app, this);
        webProfile->setPersistentCookiesPolicy(QQuickWebEngineProfile::AllowPersistentCookies);
        webProfile->setHttpCacheType(QQuickWebEngineProfile::DiskHttpCache);
        // A phone's: sites send their mobile pages (Browser.qml can ask for
        // the desktop one per tab).
        // Client hints to match (pages read them as navigator.userAgentData).
        webProfile->setHttpUserAgent(mobileAgent);
        QWebEngineClientHints *hints = webProfile->clientHints();
        hints->setPlatform(QStringLiteral("Android"));
        hints->setPlatformVersion(QStringLiteral("15.0.0"));
        hints->setIsMobile(true);
        hints->setModel(QString());
        hints->setArch(QString());
        hints->setBitness(QString());
        hints->setFormFactors({QStringLiteral("Mobile")});
        // The language pages see: the locale's tag and its language
        // ("en-US,en"; bcp47Name() would drop a likely territory).
        const QString tag = QLocale().name().replace('_', '-');
        webProfile->setHttpAcceptLanguage(tag.contains('-') ? tag + ',' + tag.section('-', 0, 0) : tag);
        webProfile->setDownloadPath(downloads());
        blocker = new Blocker(this);
        webProfile->setUrlRequestInterceptor(blocker);
        // Web notifications (a site the user allowed) go to the shell's
        // notification server; its "default" action opens the page's own.
        connect(webProfile, &QQuickWebEngineProfile::presentNotification, this, &Host::presentNotification);
        QDBusConnection::sessionBus().connect(notifyService, notifyPath, notifyService, QStringLiteral("ActionInvoked"),
                                              this, SLOT(notificationAction(uint,QString)));
        QDBusConnection::sessionBus().connect(notifyService, notifyPath, notifyService, QStringLiteral("NotificationClosed"),
                                              this, SLOT(notificationClosed(uint,uint)));

        palette = stateDir() + "/palette.json";
        stampDir = runtimeDir() + "/omarchy-mobile";
        stamp = stampDir + "/back";
        lastStamp = readFile(stamp);
        watcher.addPath(stateDir());
        if (QFile::exists(palette))
            watcher.addPath(palette);
        QDir().mkpath(stampDir);
        watcher.addPath(stampDir);
        if (QFile::exists(stamp))
            watcher.addPath(stamp);
        connect(&watcher, &QFileSystemWatcher::fileChanged, this, &Host::changed);
        connect(&watcher, &QFileSystemWatcher::directoryChanged, this, &Host::changed);
        loadTheme();
    }

    QVariantMap theme() const { return themeMap; }
    QString startUrl() const { return start; }
    QObject *profile() const { return webProfile; }
    QString downloads() const
    {
        const QString dir = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
        return dir.isEmpty() ? home() + "/Downloads" : dir;
    }
    int blockedCount() const { return blocker->count(); }
    int blocklistSize() const { return blocker->size(); }
    bool appMode() const { return !app.isEmpty(); }
    // Themes for further sites, one JSON file each in
    // ~/.config/omarchy-mobile/site-themes (README: Web apps).
    QVariantList siteThemes() const
    {
        QVariantList list;
        const QDir dir(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/omarchy-mobile/site-themes");
        for (const QString &name : dir.entryList({"*.json"}, QDir::Files, QDir::Name)) {
            const QJsonDocument document = QJsonDocument::fromJson(readFile(dir.filePath(name)).toUtf8());
            if (document.isObject())
                list << document.object().toVariantMap();
        }
        return list;
    }

    // Web apps. The icon is saved by the QML (an image of the site's icon)
    // at webAppIconPath(); addWebApp() writes the desktop entry.
    Q_INVOKABLE QString webAppIconPath(const QString &url) const
    {
        const QString slug = siteSlug(QUrl(url));
        if (slug.isEmpty())
            return QString();
        QDir().mkpath(webAppIcons());
        return webAppIcons() + "/" + slug + ".png";
    }
    Q_INVOKABLE bool addWebApp(const QString &name, const QString &url) const
    {
        const QUrl address(url);
        const QString slug = siteSlug(address);
        if (slug.isEmpty() || (address.scheme() != QLatin1String("https") && address.scheme() != QLatin1String("http")))
            return false;
        // The address as percent-encoded ASCII; anything the desktop entry's
        // quoting would have to escape is refused rather than escaped.
        QString encoded = QString::fromLatin1(address.toEncoded()).replace(QLatin1Char('$'), QStringLiteral("%24"));
        if (!QRegularExpression(QStringLiteral("^[A-Za-z0-9._~:/?#\\[\\]@!&'()*+,;=%-]+$")).match(encoded).hasMatch())
            return false;
        QString title = name.simplified();
        title.remove(QRegularExpression(QStringLiteral("[\\x00-\\x1f\\x7f]")));
        title = title.left(60);
        if (title.isEmpty())
            title = address.host();
        const QString icon = webAppIcons() + "/" + slug + ".png";
        QString entry = QStringLiteral("[Desktop Entry]\nType=Application\nName=") + title +
            QStringLiteral("\nExec=") + home() + QStringLiteral("/.local/bin/omarchy-mobile-browser --app \"") +
            encoded.replace(QLatin1Char('%'), QStringLiteral("%%")) + QStringLiteral("\"\n");
        if (QFile::exists(icon))
            entry += QStringLiteral("Icon=") + icon + QStringLiteral("\n");
        entry += QStringLiteral("Categories=Network;WebBrowser;\nX-Omarchy-Mobile-WebApp=") +
                 QString::fromLatin1(address.toEncoded()) + QStringLiteral("\n");
        QDir().mkpath(applicationsDir());
        const QString path = applicationsDir() + "/omarchy-mobile-webapp-" + slug + ".desktop";
        QFile file(path + ".tmp");
        if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
            return false;
        file.write(entry.toUtf8());
        file.close();
        QFile::remove(path);
        return file.rename(path);
    }
    // A web app's link to another site, in the browser.
    Q_INVOKABLE void openInBrowser(const QString &url) const
    {
        QProcess::startDetached(home() + "/.local/bin/omarchy-mobile-browser", {url});
    }
    // The shell brings this window forward (its request FIFO; nothing
    // happens without a shell reading it).
    Q_INVOKABLE void raise() const
    {
        if (!askShell("focus " + id.toUtf8()))
            qWarning("browser: the shell did not take the focus request");
    }
    // A line on the shell's request FIFO; false when no shell reads it.
    static bool askShell(const QByteArray &request)
    {
        const QByteArray line = request + "\n";
        const int fd = ::open(QFile::encodeName(runtimeDir() + "/omarchy-mobile-shell.fifo").constData(),
                              O_WRONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0)
            return false;
        const bool written = ::write(fd, line.constData(), line.size()) == line.size();
        ::close(fd);
        return written;
    }
    // A second start's address (empty when it had none).
    void handOver(const QString &url) { emit openRequested(url); }

    // A widget shared as an omalauncher link: its page over the home screen
    // (omarchy-mobile-owl-store open), rather than the store's web page.
    Q_INVOKABLE void openSharedWidget(const QString &url) const
    {
        QProcess::startDetached(home() + "/.local/bin/omarchy-mobile-owl-store", {QStringLiteral("open"), url});
    }
    // The shell's share sheet for this page (omarchy-mobile-share).
    Q_INVOKABLE void share(const QString &url, const QString &title) const
    {
        QProcess::startDetached(home() + "/.local/bin/omarchy-mobile-share",
                                {QStringLiteral("--title"), title, QStringLiteral("--url"), url});
    }
    // A photo for a page's file input: the camera, in its capture mode,
    // writes the shot the user keeps to the returned path (empty when the
    // camera could not be started); the page polls fileReady().
    Q_INVOKABLE QString startCapture() const
    {
        const QString dir = runtimeDir() + "/omarchy-mobile-capture";
        QDir().mkpath(dir);
        const QString path = dir + "/photo-" + QString::number(QDateTime::currentMSecsSinceEpoch()) + ".jpg";
        // Over this window through the shell, which brings it back when the
        // camera closes; started directly without a shell.
        if (askShell("over camera capture:" + path.toUtf8()))
            return path;
        if (!QProcess::startDetached(home() + "/.local/bin/omarchy-mobile-app",
                                     {QStringLiteral("launch"), QStringLiteral("camera"), "capture:" + path}))
            return QString();
        return path;
    }
    Q_INVOKABLE bool fileReady(const QString &path) const
    {
        const QFileInfo info(path);
        return info.isFile() && info.size() > 0;
    }
    // The camera roll's newest pictures, for the file picker.
    Q_INVOKABLE QStringList recentPhotos(int count) const
    {
        const QDir dir(QStandardPaths::writableLocation(QStandardPaths::PicturesLocation) + "/Camera");
        const QFileInfoList files = dir.entryInfoList({QStringLiteral("*.jpg"), QStringLiteral("*.jpeg"),
                                                       QStringLiteral("*.png")}, QDir::Files, QDir::Time);
        QStringList paths;
        for (int i = 0; i < files.size() && i < count; ++i)
            paths << files.at(i).absoluteFilePath();
        return paths;
    }

    Q_INVOKABLE void keyboard(const QString &action)
    {
        if (action == QLatin1String("show") || action == QLatin1String("hide"))
            QProcess::startDetached(home() + "/.local/bin/omarchy-mobile-keyboard", {action});
    }
    Q_INVOKABLE void copy(const QString &text)
    {
        QProcess::startDetached(QStringLiteral("sh"), {QStringLiteral("-c"), QStringLiteral("printf %s \"$1\" | wl-copy"),
                                                       QStringLiteral("copy"), text});
    }
    // Small files of the browser's own in the state directory.
    static bool stateName(const QString &name)
    {
        return QRegularExpression(QStringLiteral("^browser-[a-z0-9-]+\\.json$")).match(name).hasMatch();
    }
    Q_INVOKABLE QString readState(const QString &name) const
    {
        return stateName(name) ? readFile(stateDir() + "/" + name) : QString();
    }
    Q_INVOKABLE void writeState(const QString &name, const QString &text) const
    {
        if (!stateName(name))
            return;
        QDir().mkpath(stateDir());
        QFile file(stateDir() + "/" + name + ".tmp");
        if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            file.write(text.toUtf8());
            file.close();
            QFile::remove(stateDir() + "/" + name);
            file.rename(stateDir() + "/" + name);
        }
    }
    // Page events kept for diagnosis (renderer exits, reloads, navigations):
    // browser-events.log in the state directory, its newest 128-256 KB.
    Q_INVOKABLE void logEvent(const QString &event) const
    {
        QDir().mkpath(stateDir());
        QFile file(stateDir() + "/browser-events.log");
        if (file.size() > 256 * 1024 && file.open(QIODevice::ReadWrite)) {
            QByteArray tail = file.readAll().right(128 * 1024);
            tail = tail.mid(tail.indexOf('\n') + 1);
            file.resize(0);
            file.seek(0);
            file.write(tail);
            file.close();
        }
        if (file.open(QIODevice::Append)) {
            file.write(QStringLiteral("%1 %2 %3\n")
                           .arg(QDateTime::currentDateTime().toString(Qt::ISODateWithMs),
                                QGuiApplication::desktopFileName(), event)
                           .toUtf8());
        }
    }
    Q_INVOKABLE void refreshBlocked() { emit blockedChanged(); }
    void useDesktopAgent()
    {
        webProfile->setHttpUserAgent(QString::fromLatin1(desktopAgent));
        webProfile->clientHints()->resetAll();
    }

public slots:
    void notificationAction(uint shellId, const QString &action)
    {
        QWebEngineNotification *notification = notifications.value(shellId);
        if (!notification || action != QLatin1String("default"))
            return;
        raise();
        notification->click();
    }
    void notificationClosed(uint shellId, uint)
    {
        if (QWebEngineNotification *notification = notifications.take(shellId))
            notification->close();
    }

public:
    bool shown() const { return isShown; }
    void watch(QWindow *window)
    {
        watched = window;
        window->installEventFilter(this);
        hideTimer.setSingleShot(true);
        hideTimer.setInterval(1500);
        connect(&hideTimer, &QTimer::timeout, this, [this] {
            if (!(qtExposed && placed)) {
                exposed = false;
                updateShown();
            }
        });
        placeCheck.setSingleShot(true);
        placeCheck.setInterval(30);
        connect(&placeCheck, &QTimer::timeout, this, &Host::checkPlaced);
        followHyprland();
        updateShown();
    }
    bool eventFilter(QObject *object, QEvent *event) override
    {
        if (object == watched && event->type() == QEvent::Expose) {
            qtExposed = watched->isExposed();
            reconsider();
        }
        return QObject::eventFilter(object, event);
    }
    // Pages shown by the compositor directly (see main()), or drawn by Qt:
    // a picture of a page (grabToImage) needs Qt to draw it.
    bool directPagesAllowed = false;
    Q_INVOKABLE void directPages(bool on)
    {
        if (!watched)
            return;
        watched->setProperty("_q_webengine_direct", on && directPagesAllowed);
        watched->requestUpdate();
    }
    // A site's pages with a desktop browser's user agent (reload to apply).
    Q_INVOKABLE void setDesktop(const QString &site, bool on) { blocker->setDesktop(site, on); }
    Q_INVOKABLE bool isDesktop(const QString &site) const { return blocker->isDesktop(site); }

signals:
    void themeChanged();
    void shownChanged();
    void backRequested();
    void blockedChanged();
    void openRequested(const QString &url);

private:
    static inline const QString notifyService = QStringLiteral("org.freedesktop.Notifications");
    static inline const QString notifyPath = QStringLiteral("/org/freedesktop/Notifications");
    void presentNotification(QWebEngineNotification *notification)
    {
        // A notification with the tag of one still shown replaces it.
        uint replaces = 0;
        for (auto it = notifications.cbegin(); it != notifications.cend(); ++it) {
            if (it.value() && notification->matches(it.value())) {
                replaces = it.key();
                break;
            }
        }
        QVariantMap hints;
        hints.insert(QStringLiteral("desktop-entry"), QGuiApplication::desktopFileName());
        QDBusInterface server(notifyService, notifyPath, notifyService, QDBusConnection::sessionBus());
        const QDBusReply<uint> shellId = server.call(QStringLiteral("Notify"), appTitle(), replaces, QString(),
                                                     notification->title(), notification->message(),
                                                     QStringList{QStringLiteral("default"), QStringLiteral("Open")},
                                                     hints, -1);
        if (!shellId.isValid())
            return;
        notifications.insert(shellId.value(), notification);
        notification->show();
        // Closed by the page: take it off the shade too.
        connect(notification, &QWebEngineNotification::closed, this, [this, id = shellId.value()] {
            if (notifications.take(id))
                QDBusInterface(notifyService, notifyPath, notifyService, QDBusConnection::sessionBus())
                    .call(QStringLiteral("CloseNotification"), id);
        });
    }
public:
    // The web app's name from its desktop entry (the browser: its own).
    QString appTitle() const
    {
        const QString entry = readFile(applicationsDir() + "/" + QGuiApplication::desktopFileName() + ".desktop");
        const QRegularExpressionMatch name = QRegularExpression(QStringLiteral("^Name=(.+)$"),
                                                                QRegularExpression::MultilineOption).match(entry);
        return name.hasMatch() ? name.captured(1).trimmed() : QStringLiteral("Browser");
    }

private:
    QHash<uint, QPointer<QWebEngineNotification>> notifications;
    void updateShown()
    {
        // No file yet (the display script has not run since boot): on.
        const QString screen = readFile(stampDir + "/screen");
        const bool on = exposed && screen != QLatin1String("off") && screen != QLatin1String("ambient");
        if (on == isShown)
            return;
        isShown = on;
        qInfo("browser: window %s", on ? "shown" : "hidden");
        emit shownChanged();
    }
    bool isShown = true;
    bool exposed = true;
    bool qtExposed = true;
    bool placed = true;
    QWindow *watched = nullptr;
    QTimer hideTimer;
    void reconsider()
    {
        if (qtExposed && placed) {
            hideTimer.stop();
            if (!exposed) {
                exposed = true;
                updateShown();
            }
        } else if (exposed && !hideTimer.isActive()) {
            hideTimer.start();
        }
    }
    // Hyprland's events that move windows between shown and hidden
    // workspaces each set off a look at where this process's windows are.
    QLocalSocket hyprEvents;
    QTimer placeCheck;
    QByteArray hyprPending;
    static QString hyprDir()
    {
        const QString instance = qEnvironmentVariable("HYPRLAND_INSTANCE_SIGNATURE");
        return instance.isEmpty() ? QString() : runtimeDir() + "/hypr/" + instance;
    }
    void followHyprland()
    {
        if (hyprDir().isEmpty())
            return;
        connect(&hyprEvents, &QLocalSocket::readyRead, this, [this] {
            hyprPending += hyprEvents.readAll();
            const int end = hyprPending.lastIndexOf('\n');
            if (end < 0)
                return;
            const QList<QByteArray> lines = hyprPending.left(end).split('\n');
            hyprPending.remove(0, end + 1);
            static const QList<QByteArray> moves = {"workspace", "focusedmon", "movewindow", "openwindow",
                                                    "closewindow", "activespecial", "moveworkspace"};
            for (const QByteArray &line : lines) {
                const QByteArray name = line.left(line.indexOf(">>"));
                for (const QByteArray &move : moves) {
                    if (name == move || name == move + "v2") {
                        placeCheck.start();
                        return;
                    }
                }
            }
        });
        // Hyprland restarted: follow the new one.
        connect(&hyprEvents, &QLocalSocket::disconnected, this, [this] {
            QTimer::singleShot(2000, this, [this] { hyprEvents.connectToServer(hyprDir() + "/.socket2.sock"); });
        });
        hyprEvents.connectToServer(hyprDir() + "/.socket2.sock");
        placeCheck.start();
    }
    static QByteArray hyprQuery(const QByteArray &request)
    {
        QLocalSocket socket;
        socket.connectToServer(hyprDir() + "/.socket.sock");
        if (!socket.waitForConnected(300))
            return {};
        socket.write(request);
        socket.flush();
        QByteArray reply;
        while (socket.waitForReadyRead(300))
            reply += socket.readAll();
        return reply;
    }
    void checkPlaced()
    {
        const QJsonArray monitors = QJsonDocument::fromJson(hyprQuery("j/monitors")).array();
        const QJsonArray clients = QJsonDocument::fromJson(hyprQuery("j/clients")).array();
        if (monitors.isEmpty())
            return;
        QSet<qint64> shownSpaces;
        for (const QJsonValue &monitor : monitors) {
            const QJsonObject m = monitor.toObject();
            if (m.value(QStringLiteral("disabled")).toBool())
                continue;
            shownSpaces.insert(m.value(QStringLiteral("activeWorkspace")).toObject().value(QStringLiteral("id")).toInteger());
            const qint64 special = m.value(QStringLiteral("specialWorkspace")).toObject().value(QStringLiteral("id")).toInteger();
            if (special)
                shownSpaces.insert(special);
        }
        // No window of its own yet (starting): shown.
        bool mine = false, onScreen = false;
        for (const QJsonValue &client : clients) {
            const QJsonObject c = client.toObject();
            if (c.value(QStringLiteral("pid")).toInteger() != QCoreApplication::applicationPid())
                continue;
            mine = true;
            if (c.value(QStringLiteral("mapped")).toBool() && !c.value(QStringLiteral("hidden")).toBool()
                && shownSpaces.contains(c.value(QStringLiteral("workspace")).toObject().value(QStringLiteral("id")).toInteger()))
                onScreen = true;
        }
        const bool on = !mine || onScreen;
        if (on != placed) {
            placed = on;
            reconsider();
        }
    }
    static QString readFile(const QString &path)
    {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()).trimmed() : QString();
    }
    void loadTheme()
    {
        const QJsonDocument doc = QJsonDocument::fromJson(readFile(palette).toUtf8());
        if (doc.isObject() && doc.object().toVariantMap() != themeMap) {
            themeMap = doc.object().toVariantMap();
            // Pages see the theme as their preferred colour scheme
            // (prefers-color-scheme), so sites pick their dark or light look.
            const QColor background(themeMap.value(QStringLiteral("colors")).toMap()
                                        .value(QStringLiteral("background")).toString());
            if (background.isValid())
                QGuiApplication::styleHints()->setColorScheme(
                    background.lightnessF() < 0.5 ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
            emit themeChanged();
        }
    }
    // Files replaced by rename drop out of the watch: they are added again.
    void changed(const QString &)
    {
        if (QFile::exists(palette) && !watcher.files().contains(palette))
            watcher.addPath(palette);
        if (QFile::exists(stamp) && !watcher.files().contains(stamp))
            watcher.addPath(stamp);
        loadTheme();
        updateShown();
        const QString now = readFile(stamp);
        if (!now.isEmpty() && now != lastStamp) {
            lastStamp = now;
            if (focused())
                emit backRequested();
        }
    }
    // The back gesture is for the window on screen: this one, if Hyprland's
    // focused window is this process.
    bool focused() const
    {
        QProcess hyprctl;
        hyprctl.start(QStringLiteral("hyprctl"), {QStringLiteral("activewindow"), QStringLiteral("-j")});
        if (!hyprctl.waitForFinished(1000))
            return false;
        const QJsonObject window = QJsonDocument::fromJson(hyprctl.readAllStandardOutput()).object();
        return window.value(QStringLiteral("pid")).toInteger() == QCoreApplication::applicationPid();
    }

    QString start, app, id, palette, stampDir, stamp, lastStamp;
    QVariantMap themeMap;
    QFileSystemWatcher watcher;
    QQuickWebEngineProfile *webProfile;
    Blocker *blocker;
};

// What the pages play, as an MPRIS player on the session bus
// (org.mpris.MediaPlayer2.omarchy_browser.instancePID, while a page has
// media), for the shell's media card and, through BlueZ's mpris-proxy, a
// car's or headset's AVRCP: the title, artist, album, artwork, length,
// position and state, and play, pause, next, previous and seek.
//
// A page script (Browser.qml, mediaScript) in every frame follows the page's
// Media Session (navigator.mediaSession: metadata, playbackState, action
// handlers, position state) and its audible media elements, and reports
// through the console ("omarchy-media:" and JSON; Browser.qml hands it to
// report()): a state when something changes or the position jumps, the
// artwork as a scaled picture (or nothing, when the page may not read it:
// then it is downloaded here), and "gone" when the page leaves. The position
// runs on from the last report while playing. Each frame with media is a
// source; the player shows the one that started playing last, else the one
// that changed last. Its buttons go back to that frame (command()), to the
// page's own action handlers, else to its media element.
class Media;

class MprisRoot : public QDBusAbstractAdaptor
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.mpris.MediaPlayer2")
    Q_PROPERTY(bool CanQuit READ no)
    Q_PROPERTY(bool CanRaise READ yes)
    Q_PROPERTY(bool HasTrackList READ no)
    Q_PROPERTY(QString Identity READ identity)
    Q_PROPERTY(QString DesktopEntry READ desktopEntry)
    Q_PROPERTY(QStringList SupportedUriSchemes READ none)
    Q_PROPERTY(QStringList SupportedMimeTypes READ none)

public:
    explicit MprisRoot(Media *media);
    bool no() const { return false; }
    bool yes() const { return true; }
    QString identity() const;
    QString desktopEntry() const;
    QStringList none() const { return {}; }

public slots:
    void Raise();
    void Quit() {}

private:
    Media *media;
};

class MprisPlayer : public QDBusAbstractAdaptor
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.mpris.MediaPlayer2.Player")
    Q_PROPERTY(QString PlaybackStatus READ playbackStatus)
    Q_PROPERTY(double Rate READ rate WRITE setRate)
    Q_PROPERTY(QVariantMap Metadata READ metadata)
    Q_PROPERTY(double Volume READ volume WRITE setVolume)
    Q_PROPERTY(qlonglong Position READ position)
    Q_PROPERTY(double MinimumRate READ minimumRate)
    Q_PROPERTY(double MaximumRate READ maximumRate)
    Q_PROPERTY(bool CanGoNext READ canGoNext)
    Q_PROPERTY(bool CanGoPrevious READ canGoPrevious)
    Q_PROPERTY(bool CanPlay READ canPlay)
    Q_PROPERTY(bool CanPause READ canPause)
    Q_PROPERTY(bool CanSeek READ canSeek)
    Q_PROPERTY(bool CanControl READ canControl)

public:
    explicit MprisPlayer(Media *media);
    QString playbackStatus() const;
    double rate() const;
    void setRate(double) {}       // the page's own
    QVariantMap metadata() const;
    double volume() const { return 1.0; }
    void setVolume(double) {}     // the system's
    qlonglong position() const;
    double minimumRate() const { return std::min(1.0, rate()); }
    double maximumRate() const { return std::max(1.0, rate()); }
    bool canGoNext() const;
    bool canGoPrevious() const;
    bool canPlay() const;
    bool canPause() const;
    bool canSeek() const;
    bool canControl() const { return true; }

public slots:
    void Next();
    void Previous();
    void Pause();
    void PlayPause();
    void Stop();
    void Play();
    void Seek(qlonglong offset);
    void SetPosition(const QDBusObjectPath &track, qlonglong position);
    void OpenUri(const QString &) {}

signals:
    void Seeked(qlonglong Position);

private:
    Media *media;
};

class Media : public QObject
{
    Q_OBJECT

public:
    struct Source
    {
        QPointer<QObject> view;   // the page's WebEngineView
        QString frame;            // the frame's document, as its script named it
        bool top = true;          // the main frame's
        QString status = QStringLiteral("Paused"), title, artist, album, actions;
        QString artUrl, artFile;  // the page's artwork, and its copy here
        double duration = 0, position = 0, rate = 1;   // seconds
        qint64 at = 0;            // when the position was reported (clock, ms)
        qint64 started = 0;       // when it last began to play
        qint64 changed = 0;       // when it last reported
        quint64 track = 0;        // the track's number (mpris:trackid)
    };
    using SourcePtr = QSharedPointer<Source>;

    Media(const QString &identity, const QString &entry, QObject *parent)
        : QObject(parent), identity(identity), entry(entry),
          service(QStringLiteral("org.mpris.MediaPlayer2.omarchy_browser.instance%1").arg(QCoreApplication::applicationPid())),
          artDir(cacheDir() + "/omarchy-mobile/browser-media")
    {
        clock.start();
        // Pictures an earlier run of this app left.
        for (const QFileInfo &old : QDir(artDir).entryInfoList({entry + "-*.jpg"}, QDir::Files))
            QFile::remove(old.absoluteFilePath());
        new MprisRoot(this);
        player = new MprisPlayer(this);
        if (!QDBusConnection::sessionBus().registerObject(objectPath, this, QDBusConnection::ExportAdaptors))
            qWarning("browser: no MPRIS player (no session bus)");
    }
    ~Media()
    {
        for (const QString &file : std::as_const(artFiles))
            QFile::remove(file);
    }

    // A page script's report (Browser.qml's mediaScript).
    Q_INVOKABLE void report(QObject *view, const QString &text)
    {
        if (!view || text.size() > 1024 * 1024)
            return;
        const QJsonObject message = QJsonDocument::fromJson(text.toUtf8()).object();
        const QString frame = message.value(QStringLiteral("id")).toString();
        const QString kind = message.value(QStringLiteral("k")).toString();
        if (frame.isEmpty() || frame.size() > 32)
            return;
        SourcePtr source = find(view, frame);
        if (kind == QLatin1String("gone")) {
            if (source)
                remove(source);
            update();
            return;
        }
        if (kind == QLatin1String("art")) {
            if (source && message.value(QStringLiteral("url")).toString() == source->artUrl)
                takeArt(source, message.value(QStringLiteral("data")).toString());
            return;
        }
        if (kind != QLatin1String("state"))
            return;
        const qint64 now = clock.elapsed();
        const bool known = !source.isNull();
        if (!known) {
            source.reset(new Source);
            source->view = view;
            source->frame = frame;
            sources << source;
        }
        const double expected = known ? positionAt(*source, now) / 1e6 : 0;
        const auto text_ = [&message](const char *key) {
            return message.value(QLatin1String(key)).toString().simplified().left(300);
        };
        const QString title = text_("title"), artist = text_("artist"), album = text_("album");
        const bool newTrack = !known || title != source->title || artist != source->artist || album != source->album;
        if (newTrack)
            source->track = ++tracks;
        source->title = title;
        source->artist = artist;
        source->album = album;
        QString status = message.value(QStringLiteral("status")).toString();
        if (status != QLatin1String("Playing") && status != QLatin1String("Stopped"))
            status = QStringLiteral("Paused");
        if (status == QLatin1String("Playing") && source->status != status)
            source->started = now;
        source->status = status;
        source->top = message.value(QStringLiteral("top")).toBool(true);
        const auto number = [&message](const char *key, double fallback) {
            const double value = message.value(QLatin1String(key)).toDouble(fallback);
            return std::isfinite(value) ? value : fallback;
        };
        source->duration = std::max(0.0, number("duration", 0));
        source->position = std::max(0.0, number("position", 0));
        source->rate = number("rate", 1);
        if (source->rate <= 0)
            source->rate = 1;
        source->actions = message.value(QStringLiteral("acts")).toString();
        source->at = source->changed = now;
        const QString art = message.value(QStringLiteral("art")).toString().left(8192);
        if (art != source->artUrl) {
            dropArt(*source);
            source->artUrl = art;   // its picture follows from the page
        }
        update(newTrack || std::abs(source->position - expected) > 1.0 ? source.data() : nullptr);
    }
    // A page left (closed, reloaded, its renderer gone): its sources go.
    Q_INVOKABLE void gone(QObject *view)
    {
        for (const SourcePtr &source : QList<SourcePtr>(sources)) {
            if (source->view == view || !source->view)
                remove(source);
        }
        update();
    }

    // Whether a page is a player here (Browser.qml keeps it from freezing:
    // the player's buttons run its script).
    Q_INVOKABLE bool plays(QObject *view) const
    {
        for (const SourcePtr &source : sources) {
            if (source->view == view)
                return true;
        }
        return false;
    }

    // For the adaptors: the source on the bus.
    Source *current() const
    {
        Source *best = nullptr;
        for (const SourcePtr &source : sources) {
            if (!source->view)
                continue;
            const bool playing = source->status == QLatin1String("Playing");
            if (!best) {
                best = source.data();
                continue;
            }
            const bool bestPlaying = best->status == QLatin1String("Playing");
            if (playing != bestPlaying) {
                if (playing)
                    best = source.data();
            } else if (playing ? source->started > best->started : source->changed > best->changed) {
                best = source.data();
            }
        }
        return best;
    }
    qint64 positionAt(const Source &source, qint64 now) const
    {
        double position = source.position;
        if (source.status == QLatin1String("Playing"))
            position += (now - source.at) / 1000.0 * source.rate;
        if (source.duration > 0)
            position = std::min(position, source.duration);
        return qint64(std::max(0.0, position) * 1e6);
    }
    qint64 position() const
    {
        const Source *source = current();
        return source ? positionAt(*source, clock.elapsed()) : 0;
    }
    bool can(const QString &action) const
    {
        const Source *source = current();
        return source && source->actions.split(',').contains(action);
    }
    QDBusObjectPath trackId(const Source &source) const
    {
        return QDBusObjectPath(QStringLiteral("/org/omarchy/browser/track/%1").arg(source.track));
    }
    QVariantMap metadata() const
    {
        QVariantMap map;
        const Source *source = current();
        if (!source)
            return map;
        map.insert(QStringLiteral("mpris:trackid"), QVariant::fromValue(trackId(*source)));
        if (!source->title.isEmpty())
            map.insert(QStringLiteral("xesam:title"), source->title);
        if (!source->artist.isEmpty())
            map.insert(QStringLiteral("xesam:artist"), QStringList{source->artist});
        if (!source->album.isEmpty())
            map.insert(QStringLiteral("xesam:album"), source->album);
        if (source->duration > 0)
            map.insert(QStringLiteral("mpris:length"), qlonglong(source->duration * 1e6));
        if (!source->artFile.isEmpty())
            map.insert(QStringLiteral("mpris:artUrl"), QUrl::fromLocalFile(source->artFile).toString());
        return map;
    }
    // A button: to the page of the source on the bus.
    void act(const QString &action, double seconds = 0)
    {
        if (Source *source = current())
            emit command(source->view, source->frame, source->top, action, seconds);
    }
    void seekTo(qint64 microseconds)
    {
        const Source *source = current();
        if (!source || !can(QStringLiteral("seek")))
            return;
        if (source->duration > 0 && microseconds > qint64(source->duration * 1e6)) {
            if (can(QStringLiteral("next")))
                act(QStringLiteral("next"));
            return;
        }
        act(QStringLiteral("seek"), std::max<qint64>(0, microseconds) / 1e6);
    }

    const QString identity, entry;
    MprisPlayer *player = nullptr;

signals:
    // To Browser.qml: run the action in that frame's page script.
    void command(QObject *view, const QString &frame, bool top, const QString &action, double seconds);
    void raiseRequested();

private:
    static inline const QString objectPath = QStringLiteral("/org/mpris/MediaPlayer2");
    SourcePtr find(QObject *view, const QString &frame) const
    {
        for (const SourcePtr &source : sources) {
            if (source->view == view && source->frame == frame)
                return source;
        }
        return {};
    }
    void remove(const SourcePtr &source)
    {
        dropArt(*source);
        sources.removeAll(source);
    }
    // The properties clients are told about when they change (Position is
    // asked for; a jump is the Seeked signal).
    QVariantMap properties() const
    {
        QVariantMap map;
        map.insert(QStringLiteral("PlaybackStatus"), player->playbackStatus());
        map.insert(QStringLiteral("Rate"), player->rate());
        map.insert(QStringLiteral("MinimumRate"), player->minimumRate());
        map.insert(QStringLiteral("MaximumRate"), player->maximumRate());
        map.insert(QStringLiteral("CanGoNext"), player->canGoNext());
        map.insert(QStringLiteral("CanGoPrevious"), player->canGoPrevious());
        map.insert(QStringLiteral("CanPlay"), player->canPlay());
        map.insert(QStringLiteral("CanPause"), player->canPause());
        map.insert(QStringLiteral("CanSeek"), player->canSeek());
        return map;
    }
    QString metadataKey() const
    {
        const Source *source = current();
        return source ? QStringList{QString::number(source->track), source->title, source->artist, source->album,
                                    QString::number(source->duration, 'f', 3), source->artFile}.join(QChar(0))
                      : QString();
    }
    // After a change: the bus name while there is a source, and signals for
    // what changed. `jumped`: a source whose position jumped or whose track
    // changed.
    void update(const Source *jumped = nullptr)
    {
        for (const SourcePtr &source : QList<SourcePtr>(sources)) {
            if (!source->view)
                remove(source);
        }
        QDBusConnection bus = QDBusConnection::sessionBus();
        const Source *source = current();
        if (!source) {
            if (registered) {
                bus.unregisterService(service);
                registered = false;
                qInfo("browser: media player off the bus");
            }
            shownFrame.clear();
            return;
        }
        const QVariantMap now = properties();
        const QString key = metadataKey();
        if (!registered) {
            registered = bus.registerService(service);
            if (registered)
                qInfo("browser: media player %s", qPrintable(service));
            published = now;
            publishedKey = key;
            shownFrame = source->frame;
            return;
        }
        QVariantMap changed;
        for (auto it = now.cbegin(); it != now.cend(); ++it) {
            if (published.value(it.key()) != it.value())
                changed.insert(it.key(), it.value());
        }
        if (key != publishedKey)
            changed.insert(QStringLiteral("Metadata"), metadata());
        published = now;
        publishedKey = key;
        if (!changed.isEmpty()) {
            QDBusMessage signal = QDBusMessage::createSignal(objectPath, QStringLiteral("org.freedesktop.DBus.Properties"),
                                                             QStringLiteral("PropertiesChanged"));
            signal << QStringLiteral("org.mpris.MediaPlayer2.Player") << changed << QStringList();
            bus.send(signal);
        }
        if (source->frame != shownFrame || source == jumped)
            emit player->Seeked(position());
        shownFrame = source->frame;
    }

    // The artwork: the page's picture of it (a data: URL), else downloaded
    // here (a page may not read another site's pictures), as a 200x200 JPEG
    // file of its own for each picture (artFile). That is AVRCP's cover-art
    // thumbnail: BlueZ's responder (obexd's bip-avrcp) serves the file the
    // player's mpris:artUrl names to a car as it is, to fetch some time after
    // the track changed, so the last few pictures are kept.
    void takeArt(const SourcePtr &source, const QString &data)
    {
        if (data.startsWith(QLatin1String("data:image/")) && saveArt(source, data))
            return;
        if (source->artUrl.startsWith(QLatin1String("data:image/"))) {
            saveArt(source, source->artUrl);
            return;
        }
        const QUrl url(source->artUrl);
        if (url.scheme() != QLatin1String("https") && url.scheme() != QLatin1String("http"))
            return;
        if (!network)
            network = new QNetworkAccessManager(this);
        QNetworkRequest request(url);
        request.setTransferTimeout(15000);
        QNetworkReply *reply = network->get(request);
        QWeakPointer<Source> weak = source;
        const QString wanted = source->artUrl;
        connect(reply, &QNetworkReply::finished, this, [this, reply, weak, wanted] {
            reply->deleteLater();
            const SourcePtr source = weak.toStrongRef();
            if (!source || source->artUrl != wanted || reply->error() != QNetworkReply::NoError)
                return;
            const QByteArray bytes = reply->read(8 * 1024 * 1024);
            if (!bytes.isEmpty())
                writeArt(source, bytes);
        });
    }
    bool saveArt(const SourcePtr &source, const QString &dataUrl)
    {
        const int comma = dataUrl.indexOf(',');
        if (comma < 0 || !dataUrl.left(comma).endsWith(QLatin1String(";base64")))
            return false;
        const QByteArray bytes = QByteArray::fromBase64(QStringView(dataUrl).mid(comma + 1).toLatin1());
        return !bytes.isEmpty() && writeArt(source, bytes);
    }
    bool writeArt(const SourcePtr &source, const QByteArray &bytes)
    {
        QImage image = QImage::fromData(bytes);
        if (image.isNull())
            return false;
        // Square, from the middle, on black where it is transparent.
        image = image.scaled(200, 200, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
        QImage square(200, 200, QImage::Format_RGB32);
        square.fill(Qt::black);
        QPainter painter(&square);
        painter.drawImage((200 - image.width()) / 2, (200 - image.height()) / 2, image);
        painter.end();
        QDir().mkpath(artDir);
        const QString path = artDir + "/" + entry + "-" + QString::number(++artCount) + ".jpg";
        if (!square.save(path, "JPEG", 90))
            return false;
        artFiles << path;
        while (artFiles.size() > 8)
            QFile::remove(artFiles.takeFirst());
        source->artFile = path;
        update();
        return true;
    }
    static void dropArt(Source &source) { source.artFile.clear(); }

    const QString service, artDir;
    QList<SourcePtr> sources;
    QElapsedTimer clock;
    quint64 tracks = 0, artCount = 0;
    QStringList artFiles;   // written, the newest last
    bool registered = false;
    QVariantMap published;
    QString publishedKey, shownFrame;
    QNetworkAccessManager *network = nullptr;
};

MprisRoot::MprisRoot(Media *media) : QDBusAbstractAdaptor(media), media(media) {}
QString MprisRoot::identity() const { return media->identity; }
QString MprisRoot::desktopEntry() const { return media->entry; }
void MprisRoot::Raise() { emit media->raiseRequested(); }

MprisPlayer::MprisPlayer(Media *media) : QDBusAbstractAdaptor(media), media(media) {}
QString MprisPlayer::playbackStatus() const
{
    const Media::Source *source = media->current();
    return source ? source->status : QStringLiteral("Stopped");
}
double MprisPlayer::rate() const
{
    const Media::Source *source = media->current();
    return source ? source->rate : 1.0;
}
QVariantMap MprisPlayer::metadata() const { return media->metadata(); }
qlonglong MprisPlayer::position() const { return media->position(); }
bool MprisPlayer::canGoNext() const { return media->can(QStringLiteral("next")); }
bool MprisPlayer::canGoPrevious() const { return media->can(QStringLiteral("prev")); }
bool MprisPlayer::canPlay() const { return media->can(QStringLiteral("play")); }
bool MprisPlayer::canPause() const { return media->can(QStringLiteral("pause")); }
bool MprisPlayer::canSeek() const { return media->can(QStringLiteral("seek")); }
void MprisPlayer::Next() { if (canGoNext()) media->act(QStringLiteral("next")); }
void MprisPlayer::Previous() { if (canGoPrevious()) media->act(QStringLiteral("prev")); }
void MprisPlayer::Pause() { if (canPause()) media->act(QStringLiteral("pause")); }
void MprisPlayer::PlayPause() { media->act(QStringLiteral("playpause")); }
void MprisPlayer::Stop() { media->act(QStringLiteral("stop")); }
void MprisPlayer::Play() { if (canPlay()) media->act(QStringLiteral("play")); }
void MprisPlayer::Seek(qlonglong offset) { media->seekTo(media->position() + offset); }
void MprisPlayer::SetPosition(const QDBusObjectPath &track, qlonglong position)
{
    const Media::Source *source = media->current();
    if (source && track == media->trackId(*source) && position >= 0)
        media->seekTo(position);
}

int main(int argc, char *argv[])
{
    // Scrolling as on a phone: Chromium resamples a touch scroll to each
    // frame, as Chrome on Android does (scrollbars are off, in Browser.qml).
    // Qt Quick's merging of a frame's touch moves stays on: without it the
    // page drew at 60 instead of 120 frames a second while dragged.
    QByteArray flags = qgetenv("QTWEBENGINE_CHROMIUM_FLAGS");
    // Back and forward as on Chrome: a page left is kept, frozen, and comes
    // back as it was (its scroll, its loaded feed) instead of loading again
    // from the top (Reddit's subreddit after a post, October 20).
    flags += " --enable-features=ResamplingScrollEvents,BackForwardCache";
    // Chromium's own MPRIS player (its system media controls) goes: the
    // host's (Media) is the one. Chromium's showed each page a second time,
    // without a desktop entry, and missed pages that play through Web Audio
    // (the test dashboard's Sendspin player, October 20).
    flags += " --disable-features=HardwareMediaKeyHandling";
    qputenv("QTWEBENGINE_CHROMIUM_FLAGS", flags.trimmed());
    // With the phone's WebEngine library (qtwebengine/0003), Chromium's frame
    // clock follows Qt's frames. Starting each frame 3.5 ms before Qt's puts
    // X's frames mid-interval instead of just before Qt's next frame: a
    // third fewer refreshes without a new frame in flings (October 5).
    if (!qEnvironmentVariableIsSet("QTWEBENGINE_FRAME_PHASE_US"))
        qputenv("QTWEBENGINE_FRAME_PHASE_US", "-3500");
    // A system without locales (C or POSIX only) gave pages "en-POSIX" as
    // their language, which no browser sends: they get US English.
    if (QLocale::system().language() == QLocale::C)
        QLocale::setDefault(QLocale(QLocale::English, QLocale::UnitedStates));
    QtWebEngineQuick::initialize();
    QGuiApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("omarchy-mobile-browser"));
    app.setDesktopFileName(QStringLiteral("omarchy-mobile-browser"));

    QStringList args = app.arguments().mid(1);
    // --desktop: the whole profile presents itself as a desktop browser, to
    // pages' scripts too (Snapchat's web client sends phones to its app).
    const bool desktopSite = args.removeAll(QStringLiteral("--desktop")) > 0;
    QString webApp;
    if (args.size() == 2 && args.at(0) == QLatin1String("--app")) {
        webApp = siteSlug(QUrl(args.at(1)));
        if (webApp.isEmpty())
            return 2;
        args.removeFirst();
    }
    const bool desktop = desktopSite || desktopApps.contains(webApp);
    const QString start = !args.isEmpty() ? args.at(0) : qEnvironmentVariable("OMARCHY_MOBILE_APP_ARG");
    // The Wayland app ID: the shell's drawer and switcher know the window by it.
    const QString id = webApp.isEmpty() ? QStringLiteral("omarchy-mobile-browser")
                                        : QStringLiteral("omarchy-mobile-webapp-") + webApp;
    app.setDesktopFileName(id);

    // One process: a running one takes the address and comes forward.
    const QString instance = runtimeDir() + "/" + id + ".sock";
    {
        QLocalSocket running;
        running.connectToServer(instance);
        if (running.waitForConnected(500)) {
            running.write((start + "\n").toUtf8());
            running.waitForBytesWritten(1000);
            running.disconnectFromServer();
            return 0;
        }
    }
    QLocalServer::removeServer(instance);
    QLocalServer server;
    server.setSocketOptions(QLocalServer::UserAccessOption);
    if (!server.listen(instance))
        qWarning("browser: no single-instance socket at %s", qPrintable(instance));

    Host host(start, webApp, id, &app);
    if (desktop)
        host.useDesktopAgent();
    QObject::connect(&server, &QLocalServer::newConnection, &host, [&server, &host] {
        while (QLocalSocket *other = server.nextPendingConnection()) {
            QObject::connect(other, &QLocalSocket::readyRead, other, [other, &host] {
                if (!other->canReadLine())
                    return;
                host.handOver(QString::fromUtf8(other->readLine()).trimmed());
                other->disconnectFromServer();
            });
            QObject::connect(other, &QLocalSocket::disconnected, other, &QObject::deleteLater);
        }
    });
    // Pages shown by the compositor directly (the phone's WebEngine library,
    // qtwebengine/0007): Chromium's frames go to Hyprland as a sub-surface
    // below the window, which leaves a transparent hole for them, so the
    // window needs an alpha channel. Only what changed is redrawn, in
    // Chromium and Hyprland, and Qt draws nothing for a page's frames.
    // OMARCHY_BROWSER_DIRECT=0 has Qt draw them, as before.
    const bool direct = qEnvironmentVariable("OMARCHY_BROWSER_DIRECT") != QLatin1String("0");
    if (direct)
        QQuickWindow::setDefaultAlphaBuffer(true);
    host.directPagesAllowed = direct;
    // What its pages play, on the session bus as the web app (or "Browser").
    Media media(host.appTitle(), id, &app);
    QObject::connect(&media, &Media::raiseRequested, &host, &Host::raise);
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("host"), &host);
    engine.rootContext()->setContextProperty(QStringLiteral("mpris"), &media);
    // Browser.qml beside the program in the source tree, else installed.
    QString qml = QCoreApplication::applicationDirPath() + "/Browser.qml";
    if (!QFile::exists(qml))
        qml = dataDir() + "/Browser.qml";
    engine.load(QUrl::fromLocalFile(qml));
    if (engine.rootObjects().isEmpty())
        return 1;
    if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst())) {
        host.watch(window);
        host.directPages(true);
    }
    return app.exec();
}

#include "main.moc"
