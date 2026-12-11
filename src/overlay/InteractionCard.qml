import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Native card for everything opencode asks mid-turn: permission requests, questions (1..n, single/multiple choice,
// typed answers) and forms. Look only: all state, drafts and validation live in the C++ InteractionState
// (`interaction`), which this card reads and calls. Keyboard: 1-9 pick an option, Left/Right move between
// questions, Ctrl+Enter or Enter on the last question submits; permissions: Y once, A always, N reject.
Rectangle {
    id: root
    property var theme
    property real s: 1.0
    property var interaction                 // InteractionState
    readonly property bool isQuestion: interaction.kind === "question"
    readonly property bool isForm: interaction.kind === "form"
    readonly property bool isPermission: interaction.kind === "permission"

    visible: interaction.active
    implicitHeight: col.implicitHeight + Math.round(16 * s)
    radius: Math.round(10 * s)
    color: Qt.rgba(theme.accent.r, theme.accent.g, theme.accent.b, 0.08)
    border.width: 1
    border.color: Qt.rgba(theme.accent.r, theme.accent.g, theme.accent.b, 0.45)
    focus: visible
    activeFocusOnTab: true

    Keys.onPressed: (e) => {
        if (interaction.busy) return
        if (isPermission) {
            if (e.key === Qt.Key_Y) { interaction.allowOnce(); e.accepted = true }
            else if (e.key === Qt.Key_A) { interaction.allowAlways(); e.accepted = true }
            else if (e.key === Qt.Key_N) { interaction.reject(); e.accepted = true }
        } else if (isQuestion) {
            if (e.key >= Qt.Key_1 && e.key <= Qt.Key_9) { interaction.toggleOption(e.key - Qt.Key_1); e.accepted = true }
            else if (e.key === Qt.Key_Right) { interaction.next(); e.accepted = true }
            else if (e.key === Qt.Key_Left) { interaction.back(); e.accepted = true }
            else if ((e.key === Qt.Key_Return || e.key === Qt.Key_Enter) && (e.modifiers & Qt.ControlModifier)) { interaction.submit(); e.accepted = true }
        } else if (isForm && (e.key === Qt.Key_Return || e.key === Qt.Key_Enter) && (e.modifiers & Qt.ControlModifier)) {
            interaction.submit(); e.accepted = true
        }
    }

    component Opt: Rectangle {              // one selectable choice (radio or check look)
        property bool checked: false
        property bool multi: false
        property string label: ""
        property string description: ""
        property int number: 0
        signal toggled()
        Layout.fillWidth: true
        implicitHeight: optRow.implicitHeight + Math.round(8 * root.s)
        radius: Math.round(7 * root.s)
        color: checked ? Qt.rgba(root.theme.accent.r, root.theme.accent.g, root.theme.accent.b, 0.18)
                       : (optHover.hovered ? Qt.rgba(root.theme.text.r, root.theme.text.g, root.theme.text.b, 0.06) : "transparent")
        border.width: 1
        border.color: checked ? root.theme.accent : root.theme.border
        Accessible.role: multi ? Accessible.CheckBox : Accessible.RadioButton
        Accessible.name: label
        Accessible.checked: checked
        HoverHandler { id: optHover; cursorShape: Qt.PointingHandCursor }
        TapHandler { onTapped: parent.toggled() }
        RowLayout {
            id: optRow
            anchors.fill: parent
            anchors.margins: Math.round(5 * root.s)
            spacing: Math.round(7 * root.s)
            Rectangle {
                Layout.preferredWidth: Math.round(13 * root.s); Layout.preferredHeight: Layout.preferredWidth
                Layout.alignment: Qt.AlignTop
                radius: multi ? Math.round(3 * root.s) : width / 2
                color: checked ? root.theme.accent : "transparent"
                border.width: 1; border.color: checked ? root.theme.accent : root.theme.textDim
            }
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 0
                Label {
                    Layout.fillWidth: true
                    text: (number > 0 && number < 10 ? number + ". " : "") + label
                    wrapMode: Text.Wrap; color: root.theme.text
                    font.pixelSize: Math.round(11.5 * root.s); font.bold: checked
                }
                Label {
                    Layout.fillWidth: true
                    visible: description !== ""
                    text: description
                    wrapMode: Text.Wrap; color: root.theme.textDim
                    font.pixelSize: Math.round(10 * root.s)
                }
            }
        }
    }

    ColumnLayout {
        id: col
        anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top
        anchors.margins: Math.round(8 * root.s)
        spacing: Math.round(6 * root.s)

        RowLayout {                                         // header
            Layout.fillWidth: true
            Label {
                Layout.fillWidth: true
                text: isPermission ? qsTr("Permission needed") : (interaction.title || qsTr("Question"))
                elide: Text.ElideRight; color: root.theme.accent
                font.pixelSize: Math.round(11.5 * root.s); font.bold: true
            }
            Label {
                visible: interaction.fromSubagent
                text: qsTr("sub-agent"); color: root.theme.textDim; font.pixelSize: Math.round(10 * root.s)
            }
            Label {
                visible: interaction.pendingCount > 1
                text: qsTr("+%1 waiting").arg(interaction.pendingCount - 1)
                color: root.theme.textDim; font.pixelSize: Math.round(10 * root.s)
            }
        }

        Flickable {                                          // body scrolls when it is taller than the card allows
            id: flick
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(body.implicitHeight, Math.round(240 * root.s))
            contentHeight: body.implicitHeight
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar { policy: flick.contentHeight > flick.height ? ScrollBar.AlwaysOn : ScrollBar.AlwaysOff }

            ColumnLayout {
                id: body
                width: flick.width - Math.round(10 * root.s)
                spacing: Math.round(5 * root.s)

                // ---- permission
                Label {
                    Layout.fillWidth: true
                    visible: isPermission && text !== ""
                    text: isPermission ? (interaction.permission.message || "") : ""
                    wrapMode: Text.Wrap; color: root.theme.text; font.pixelSize: Math.round(11.5 * root.s)
                }
                Label {
                    Layout.fillWidth: true
                    visible: isPermission
                    text: isPermission ? qsTr("Action: %1").arg(interaction.permission.action || "") : ""
                    wrapMode: Text.Wrap; color: root.theme.textDim; font.pixelSize: Math.round(10.5 * root.s)
                }
                Repeater {
                    model: isPermission ? interaction.permission.resources : []
                    delegate: Label {
                        Layout.fillWidth: true
                        text: modelData
                        wrapMode: Text.WrapAnywhere; color: root.theme.text
                        font.family: root.theme.codeFamily; font.pixelSize: Math.round(10.5 * root.s)
                    }
                }
                Repeater {
                    model: isPermission ? interaction.permission.details : []
                    delegate: Label {
                        Layout.fillWidth: true
                        text: modelData.key + ": " + modelData.value
                        wrapMode: Text.WrapAnywhere; color: root.theme.textDim; font.pixelSize: Math.round(10 * root.s)
                    }
                }

                // ---- question
                Label {
                    Layout.fillWidth: true
                    visible: isQuestion
                    text: isQuestion ? interaction.question.text : ""
                    wrapMode: Text.Wrap; color: root.theme.text; font.pixelSize: Math.round(11.5 * root.s)
                }
                Repeater {
                    model: isQuestion ? interaction.question.options : []
                    delegate: Opt {
                        multi: interaction.question.multiple
                        checked: modelData.selected
                        label: modelData.label
                        description: modelData.description
                        number: index + 1
                        onToggled: interaction.toggleOption(index)
                    }
                }
                TextField {
                    id: typed
                    Layout.fillWidth: true
                    visible: isQuestion && interaction.question.custom
                    enabled: !interaction.busy
                    placeholderText: qsTr("Type your own answer")
                    text: isQuestion ? interaction.question.customText : ""
                    onTextEdited: interaction.setCustomText(text)
                    font.pixelSize: Math.round(11.5 * root.s)
                    Accessible.name: qsTr("Custom answer")
                }

                // ---- form
                Label {
                    Layout.fillWidth: true
                    visible: isForm && interaction.formUrl !== ""
                    text: interaction.formUrl
                    wrapMode: Text.WrapAnywhere; color: root.theme.text; font.pixelSize: Math.round(10.5 * root.s)
                }
                Repeater {
                    model: isForm ? interaction.fields : []
                    delegate: ColumnLayout {
                        id: fld
                        Layout.fillWidth: true
                        spacing: Math.round(2 * root.s)
                        readonly property var f: modelData
                        Label {
                            Layout.fillWidth: true
                            text: f.title + (f.required ? " *" : "")
                            color: root.theme.text; font.bold: true; font.pixelSize: Math.round(11 * root.s)
                            wrapMode: Text.Wrap
                        }
                        Label {
                            Layout.fillWidth: true
                            visible: f.description !== ""
                            text: f.description; wrapMode: Text.Wrap
                            color: root.theme.textDim; font.pixelSize: Math.round(10 * root.s)
                        }
                        TextField {
                            Layout.fillWidth: true
                            visible: f.input === "text" || f.input === "number" || f.input === "integer"
                            enabled: !interaction.busy
                            text: f.text
                            placeholderText: f.placeholder
                            inputMethodHints: f.input === "text" ? Qt.ImhNone : Qt.ImhFormattedNumbersOnly
                            onTextEdited: interaction.setFieldText(f.key, text)
                            font.pixelSize: Math.round(11.5 * root.s)
                            Accessible.name: f.title
                        }
                        Switch {
                            visible: f.input === "boolean"
                            enabled: !interaction.busy
                            checked: f.checked
                            text: checked ? qsTr("Yes") : qsTr("No")
                            onToggled: interaction.setFieldBool(f.key, checked)
                            Accessible.name: f.title
                        }
                        Repeater {
                            model: (f.input === "select" || f.input === "multiselect") ? f.options : []
                            delegate: Opt {
                                multi: f.input === "multiselect"
                                checked: modelData.selected
                                label: modelData.label
                                description: modelData.description
                                onToggled: f.input === "multiselect" ? interaction.toggleFieldOption(f.key, modelData.value)
                                                                      : interaction.selectFieldOption(f.key, modelData.value)
                            }
                        }
                        TextField {
                            Layout.fillWidth: true
                            visible: (f.input === "select" || f.input === "multiselect") && f.custom
                            enabled: !interaction.busy
                            placeholderText: qsTr("Other…")
                            text: f.customText
                            onTextEdited: interaction.setFieldCustom(f.key, text)
                            font.pixelSize: Math.round(11.5 * root.s)
                        }
                        Label {
                            Layout.fillWidth: true
                            visible: f.error !== ""
                            text: f.error; wrapMode: Text.Wrap
                            color: root.theme.danger; font.pixelSize: Math.round(10 * root.s)
                        }
                    }
                }
            }
        }

        Label {                                              // the server's reason, or what is missing
            Layout.fillWidth: true
            visible: interaction.error !== ""
            text: interaction.error
            wrapMode: Text.Wrap; color: root.theme.danger; font.pixelSize: Math.round(10.5 * root.s)
        }

        RowLayout {                                          // actions
            Layout.fillWidth: true
            spacing: Math.round(6 * root.s)

            // question navigation
            PillButton { theme: root.theme; s: root.s; visible: isQuestion && interaction.questionCount > 1
                         enabled: interaction.questionIndex > 0; text: qsTr("Back"); tint: root.theme.textDim
                         onClicked: interaction.back() }
            Row {
                visible: isQuestion && interaction.questionCount > 1
                spacing: Math.round(4 * root.s)
                Repeater {
                    model: isQuestion ? interaction.questionStates : []
                    delegate: Rectangle {
                        width: Math.round(8 * root.s); height: width; radius: width / 2
                        color: modelData ? root.theme.accent : "transparent"
                        border.width: index === interaction.questionIndex ? 2 : 1
                        border.color: index === interaction.questionIndex ? root.theme.text : root.theme.textDim
                        TapHandler { onTapped: interaction.goTo(index) }
                    }
                }
            }
            PillButton { theme: root.theme; s: root.s
                         visible: isQuestion && interaction.questionIndex < interaction.questionCount - 1
                         text: qsTr("Next"); onClicked: interaction.next() }
            Item { Layout.fillWidth: true }

            PillButton { theme: root.theme; s: root.s; visible: isPermission; enabled: !interaction.busy
                         text: qsTr("Allow once"); onClicked: interaction.allowOnce() }
            PillButton { theme: root.theme; s: root.s; visible: isPermission; enabled: !interaction.busy
                         text: qsTr("Always allow"); onClicked: interaction.allowAlways() }
            PillButton { theme: root.theme; s: root.s; visible: isPermission; enabled: !interaction.busy
                         text: qsTr("Reject"); tint: root.theme.danger; onClicked: interaction.reject() }

            PillButton { theme: root.theme; s: root.s
                         visible: (isQuestion && interaction.questionIndex === interaction.questionCount - 1) || (isForm && interaction.formUrl === "")
                         enabled: !interaction.busy && (isForm || interaction.canSubmit)
                         text: interaction.busy ? qsTr("Sending…") : qsTr("Submit"); onClicked: interaction.submit() }
            PillButton { theme: root.theme; s: root.s; visible: isForm && interaction.formUrl !== ""
                         text: qsTr("Open link"); onClicked: interaction.openFormUrl() }
            PillButton { theme: root.theme; s: root.s; visible: isQuestion || isForm; enabled: !interaction.busy
                         text: isForm ? qsTr("Cancel") : qsTr("Dismiss"); tint: root.theme.danger
                         onClicked: interaction.reject() }
        }
    }
}
