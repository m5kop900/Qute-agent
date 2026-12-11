import QtQuick
import QtTest

// The native card (src/overlay/InteractionCard.qml) driven by the real C++ InteractionState: what it shows for a
// question, a permission and a form, and that its controls reach the state (and so, in the app, the server).
TestCase {
    name: "InteractionCard"
    width: 420
    height: 600
    when: windowShown
    visible: true

    QtObject {
        id: themeStub
        readonly property color accent: "#6ea8ff"
        readonly property color text: "#1d2033"
        readonly property color textDim: "#8a8fa3"
        readonly property color danger: "#d94c4c"
        readonly property color input: "#ffffff"
        readonly property color border: "#dddddd"
        readonly property string codeFamily: "monospace"
    }

    property var card: null

    function init() {
        interactions.clear()
        const c = Qt.createComponent(Qt.resolvedUrl("../../src/overlay/InteractionCard.qml"))
        if (c.status !== Component.Ready) { console.log(c.errorString()); fail("InteractionCard.qml did not load") }
        card = c.createObject(this, { theme: themeStub, s: 1.0, interaction: interactions, width: 380 })
        verify(card !== null)
    }
    function cleanup() { interactions.clear(); card.destroy() }

    function ev(type, json) { testClient.injectEvent(type, JSON.parse(json)) }

    function test_hidden_when_nothing_is_pending() {
        compare(card.visible, false)
    }

    function test_question_card_shows_and_records_choices() {
        ev("question.asked", '{"id":"q1","questions":[' +
           '{"question":"Pick one","header":"Choice","options":[{"label":"A","description":"first"},{"label":"B","description":"second"}]},' +
           '{"question":"Pick many","header":"More","multiple":true,"options":[{"label":"X","description":""},{"label":"Y","description":""}]}]}')
        compare(card.visible, true)
        compare(card.isQuestion, true)
        compare(interactions.title, "Choice")
        card.forceActiveFocus()
        tryVerify(function() { return card.activeFocus }, 1000)
        keyClick(Qt.Key_2)                                  // keyboard: option 2
        compare(interactions.question.options[1].selected, true)
        keyClick(Qt.Key_Right)                              // keyboard: next question
        compare(interactions.questionIndex, 1)
        keyClick(Qt.Key_1); keyClick(Qt.Key_2)
        compare(interactions.canSubmit, true)
        keyClick(Qt.Key_Left)
        compare(interactions.question.options[1].selected, true)   // answer kept while navigating
    }

    function test_permission_card_lists_resources() {
        ev("permission.asked", '{"id":"p1","action":"bash","message":"Run a command","resources":["rm -rf build"]}')
        compare(card.isPermission, true)
        compare(interactions.permission.resources[0], "rm -rf build")
        verify(card.implicitHeight > 40)
    }

    function test_form_card_exposes_fields_and_hides_conditional_ones() {
        ev("form.created", '{"id":"f1","title":"Settings","fields":[' +
           '{"key":"on","type":"boolean","title":"Enable"},{"key":"why","type":"string","title":"Why","when":[{"key":"on","op":"eq","value":true}]}]}')
        compare(card.isForm, true)
        compare(interactions.fields.length, 1)
        interactions.setFieldBool("on", true)
        compare(interactions.fields.length, 2)
    }
}
