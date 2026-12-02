#include <QCoreApplication>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQuickStyle>
#include <QString>

int main(int argc, char *argv[]) {
	const QGuiApplication app(argc, argv);
	QGuiApplication::setApplicationName(QStringLiteral("exchange_viewer"));
	QQuickStyle::setStyle(QStringLiteral("Basic"));

	QQmlApplicationEngine engine;
	QObject::connect(
		&engine,
		&QQmlApplicationEngine::objectCreationFailed,
		&app,
		[] { QCoreApplication::exit(1); },
		Qt::QueuedConnection);
	engine.loadFromModule("Exchange.Viewer", "Main");
	return QGuiApplication::exec();
}
