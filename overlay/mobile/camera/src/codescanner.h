#pragma once

#include <QByteArray>
#include <QSize>
#include <QString>

// QR codes in a grey picture (a viewfinder frame's luma), through quirc:
// the first one that reads, mirrored ones too; empty if none does. Runs off
// the GUI thread.
namespace CodeScanner {

QString decode(const QByteArray &luma, QSize size);

} // namespace CodeScanner
