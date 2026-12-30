#pragma once

#include <QByteArray>
#include <QImage>
#include <QString>
#include <QStringList>

#include <vector>

namespace Portrait {

// How much of each pixel is the person (0..1), at the model's size (*mw x
// *mh, the shorter side about 512), from helper; empty with *error set
// where it fails. Runs off the GUI thread.
std::vector<float> matte(const QImage &image, const QStringList &helper, int *mw, int *mh, QString *error);

// Portrait mode's background blur on a finished JPEG: the person's matte
// from helper (a command: portrait-matte.py on ONNX Runtime, see there),
// the rest blurred as a lens would with the subject sharp, its own light
// not spilling into the blur. strength 0..1 (how wide the blur is). The
// metadata of the JPEG stays. Empty, with *error set, where it fails.
// Runs off the GUI thread.
QByteArray apply(const QByteArray &jpeg, const QStringList &helper, double strength, QString *error);

} // namespace Portrait
