// SPDX-FileCopyrightText: 2026 Entergalactic LC
// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// About CanAwesome: version, copyright, and every license the shipped binaries carry (embedded at build
// time from the repository's LICENSE, NOTICE.md, THIRD_PARTY_NOTICES.md and licenses/).
Dialog {
    id: about
    objectName: "aboutDialog"
    title: qsTr("About CanAwesome")
    modal: true
    standardButtons: Dialog.Close
    width: Math.min(820, parent !== null ? parent.width - 80 : 820)
    height: Math.min(640, parent !== null ? parent.height - 80 : 640)
    anchors.centerIn: parent
    Overlay.modal: Rectangle { color: "#99000000" }

    // Product shows the splash picture; the rest are texts.
    readonly property var documents: [
        { title: qsTr("Product"), product: true },
        { title: qsTr("Notice"), file: "NOTICE.md", markdown: true },
        { title: qsTr("Third-party"), file: "THIRD_PARTY_NOTICES.md", markdown: true },
        { title: qsTr("GPL-3.0 (CanAwesome)"), file: "LICENSE", markdown: false },
        { title: qsTr("LGPL-3.0 (Qt, FFmpeg)"), file: "licenses/LGPL-3.0.txt", markdown: false },
        { title: qsTr("MIT (QuickJS-ng)"), file: "licenses/MIT-quickjs-ng.txt", markdown: false },
        { title: qsTr("MIT (whisper.cpp)"), file: "licenses/MIT-whisper.cpp.txt", markdown: false },
        { title: qsTr("MIT (nlohmann/json)"), file: "licenses/MIT-nlohmann-json.txt", markdown: false },
        { title: qsTr("MIT (ONNX Runtime)"), file: "licenses/MIT-onnxruntime.txt", markdown: false },
        { title: qsTr("MIT (YuNet face model)"), file: "licenses/MIT-yunet.txt", markdown: false },
        { title: qsTr("BSD-2-Clause (OpenH264)"), file: "licenses/BSD-2-Clause-openh264.txt", markdown: false }
    ]
    property string shownText: ""

    function show(index) {
        const doc = documents[index]
        if (doc.product === true) {
            about.shownText = ""
            return
        }
        const text = notices[doc.file]
        about.shownText = text !== undefined ? text : qsTr("(missing from this build: %1)").arg(doc.file)
    }
    onOpened: show(documentList.currentIndex)
    // Shows document `index` of `documents`.
    function select(index) {
        documentList.currentIndex = index
        show(index)
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 10

        Label {
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
            textFormat: Text.StyledText
            text: "<b>" + qsTr("CanAwesome %1").arg(appVersion) + "</b>" + (portableMode ? qsTr(" (portable)") : "")
                  + "<br>" + buildSummary
                  + "<br>" + qsTr("Copyright © 2026 Entergalactic LC. Free software under the GNU General Public License, version 3 or later, with no warranty.")
                  + "<br>" + qsTr("Built with Qt %1.").arg(qtVersion)
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 10

            ListView {
                id: documentList
                objectName: "aboutDocuments"
                Layout.preferredWidth: 200
                Layout.fillHeight: true
                clip: true
                model: about.documents
                currentIndex: 0
                onCurrentIndexChanged: about.show(currentIndex)
                delegate: ItemDelegate {
                    required property var modelData
                    required property int index
                    width: ListView.view.width
                    text: modelData.title
                    highlighted: ListView.isCurrentItem
                    onClicked: documentList.currentIndex = index
                }
            }

            // Product: the splash picture, as shown while CanAwesome starts.
            Image {
                objectName: "aboutSplash"
                visible: about.documents[documentList.currentIndex].product === true
                Layout.fillWidth: true
                Layout.fillHeight: true
                source: "qrc:/splash/splash.jpg"
                fillMode: Image.PreserveAspectFit
                verticalAlignment: Image.AlignTop
                smooth: true
                mipmap: true
            }

            ScrollView {
                visible: about.documents[documentList.currentIndex].product !== true
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                TextArea {
                    objectName: "aboutText"
                    readOnly: true
                    selectByMouse: true
                    wrapMode: TextEdit.Wrap
                    textFormat: about.documents[documentList.currentIndex].markdown ? TextEdit.MarkdownText : TextEdit.PlainText
                    font.family: about.documents[documentList.currentIndex].markdown ? Qt.application.font.family : "Consolas"
                    text: about.shownText
                    // Links to another document here open it; web links open in the browser.
                    onLinkActivated: link => {
                        for (let i = 0; i < about.documents.length; ++i) {
                            if (about.documents[i].file === link) {
                                documentList.currentIndex = i
                                return
                            }
                        }
                        if (link.startsWith("https://")) Qt.openUrlExternally(link)
                    }
                }
            }
        }
    }
}
