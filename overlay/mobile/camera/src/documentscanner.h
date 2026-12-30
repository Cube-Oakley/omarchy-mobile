#pragma once

#include <QObject>
#include <QString>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

class QImage;

// Stock's document scan: the page's four corners found in a photo, and the
// page cut out square-on (a perspective warp at full resolution), its
// uneven light taken out so paper turns white and ink stays ("enhanced"),
// or in grey, or as photographed ("original"). Work runs off the GUI thread.
class DocumentScanner : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)

public:
    explicit DocumentScanner(QObject *parent = nullptr);

    bool busy() const { return busy_; }

    // The page's corners in the photo (upright, as its EXIF orientation shows
    // it), as eight numbers 0..1: top left, top right, bottom right, bottom
    // left x, y; the whole photo if no page stands out. detected() follows.
    Q_INVOKABLE void detect(const QString &path);
    // The page inside corners (as detect() gives them) saved as a JPEG
    // beside the photo, named after it with "_scan"; style "enhanced",
    // "grey" or "original". scanned() follows.
    Q_INVOKABLE void scan(const QString &path, const QVariantList &corners, const QString &style);

    // The same, at once (for tests and other engines).
    static QVariantList findPage(const QImage &image, bool *found = nullptr);
    static QImage flatten(const QImage &image, const QVariantList &corners, const QString &style);

Q_SIGNALS:
    void busyChanged();
    void detected(const QString &path, const QVariantList &corners, bool found);
    void scanned(const QString &path, const QString &error);

private:
    void setBusy(bool busy);
    bool busy_ = false;
};
