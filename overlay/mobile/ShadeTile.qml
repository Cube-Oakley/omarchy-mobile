import QtQuick
// One of the shade's four glances (Wi-Fi, battery, time, weather) in a row:
// the symbol and the one value that matters; a tap opens its details. Small,
// so the notifications below stay in sight (owner, October 20: the 2x2 cards
// pushed them past the bottom of the screen). The subtitle shows only when
// a tile is wide enough for it.
Rectangle {
    id: tile
    property string symbol: ""
    property string title: ""
    property string subtitle: ""
    property bool highlight: false
    signal clicked()
    implicitHeight: 68
    radius: MobileTheme.radius(18)
    color: tap.pressed ? MobileTheme.muted : highlight ? MobileTheme.selection : MobileTheme.surface
    border.width: highlight ? 1 : 0
    border.color: MobileTheme.accent
    Text { font.family: MobileTheme.fontFamily; x: 12; y: 9; text: tile.symbol; color: MobileTheme.accent; font.pixelSize: 19 }
    Text {
        font.family: MobileTheme.fontFamily; x: 12; y: 37; width: parent.width - 24
        text: tile.title; textFormat: Text.PlainText; elide: Text.ElideRight
        color: MobileTheme.foreground; font.pixelSize: 15; font.bold: true
    }
    Text {
        font.family: MobileTheme.fontFamily
        visible: tile.width > 180 && tile.subtitle !== ""
        anchors.right: parent.right; anchors.rightMargin: 12; y: 12
        width: parent.width - 60; horizontalAlignment: Text.AlignRight
        text: tile.subtitle; textFormat: Text.PlainText; elide: Text.ElideRight
        color: MobileTheme.secondary; font.pixelSize: 11
    }
    TapHandler { id: tap; onTapped: tile.clicked() }
}
