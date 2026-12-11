#include "appconfig.h"
#include "interactionstate.h"
#include "opencodeclient.h"

#include <QQmlContext>
#include <QQmlEngine>
#include <QtQuickTest>

// The card is tested with the same style the app uses for its "custom" look (Basic). A native style such as KDE's
// qqc2-desktop-style needs a QApplication (Qt Widgets), which QuickTest does not create: it crashes while polishing.
static const bool s_basicStyle = [] { qputenv("QT_QUICK_CONTROLS_STYLE", "Basic"); return true; }();

// Separate from tst_composer_ui on purpose: loads src/overlay/InteractionCard.qml against the real InteractionState.
class Setup : public QObject {
    Q_OBJECT
public slots:
    void qmlEngineAvailable(QQmlEngine *engine)
    {
        static AppConfig config;
        static OpenCodeClient client(&config);
        static InteractionState interactions(&client);
        engine->rootContext()->setContextProperty(QStringLiteral("interactions"), &interactions);
        engine->rootContext()->setContextProperty(QStringLiteral("testClient"), &client);
    }
};

QUICK_TEST_MAIN_WITH_SETUP(tst_interaction_card_ui, Setup)

#include "tst_interaction_card_ui.moc"
