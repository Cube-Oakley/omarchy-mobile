#pragma once

#include <QByteArray>
#include <QRgb>
#include <QSizeF>
#include <QString>
#include <QStringList>

namespace IdPhoto {

// Stock's ID photo from a finished JPEG: the person (Portrait's matte, from
// helper) over a plain background, cut around their head and shoulders to
// a photo of millimetres (width x height; the head about two thirds of its
// height, as passport rules ask), upright, at 600 dpi. Empty, with
// *error set, where it fails. Runs off the GUI thread.
QByteArray apply(const QByteArray &jpeg, const QStringList &helper, QRgb background, QSizeF millimetres,
                 QString *error);

} // namespace IdPhoto
