#include "recorder-update.hpp"

#include <QCoreApplication>
#include <QTimer>
#include <cstring>
#include <iostream>

static QByteArray manifest(const char *version, const char *url)
{
	return QByteArray("{\"schema\":1,\"releases\":{\"macos-arm64\":{"
			  "\"version\":\"") +
	       version +
	       "\",\"minObsVersion\":\"32.1\",\"maxObsVersion\":\"33.9\","
	       "\"minOsVersion\":\"12.0\",\"downloadUrl\":\"" +
	       url + "\"}}}";
}

static bool offers(const QByteArray &data, const char *obs = "33.0.3")
{
	return findRecorderUpdate(data, QStringLiteral("macos-arm64"),
				  QStringLiteral("1.0.1"),
				  QString::fromLatin1(obs),
				  QVersionNumber(15, 0))
		.has_value();
}

int main(int argc, char **argv)
{
	QCoreApplication app(argc, argv);
	const char *page = "https://virtuedit.com/download";

	const bool rules =
		offers(manifest("1.0.2", page)) &&
		!offers(manifest("1.0.1", page)) &&
		!offers(manifest("1.0.0", page)) &&
		!offers(manifest("1.0.2", page), "34.0.0") &&
		!offers(manifest("1.0.2", "https://example.com/download")) &&
		!offers(manifest("1.0.2", "http://virtuedit.com/download")) &&
		!offers("not json");
	if (!rules) {
		std::cerr << "update rules\n";
		return 1;
	}
	if (argc < 2 || std::strcmp(argv[1], "--live") != 0)
		return 0;

	fetchRecorderManifest(&app, [](const QByteArray &data) {
		std::cout << data.toStdString() << std::endl;
		QCoreApplication::exit(data.contains("\"schema\"") ? 0 : 1);
	});
	QTimer::singleShot(15000, &app, []() { QCoreApplication::exit(2); });
	return app.exec();
}
