// SPDX-License-Identifier: GPL-3.0-or-later
#include "Window.h"
#include "CatalogUpdate.h"
#include "LabelFonts.h"
#include "Preferences.h"
#include <QApplication>
#include <QCommandLineParser>
#include <QFileInfo>
#include <QImageReader>
#include <QMessageBox>
#include <QSslSocket>
#include <QStyleHints>
#include <QTimer>
#include <QWindow>

using namespace moon;
int main(int argc,char **argv) {
    configureRegistrationThreads();
    QApplication app(argc,argv);
    // Keep native window chrome in the same appearance as the dark editor.
    app.styleHints()->setColorScheme(Qt::ColorScheme::Dark);
    app.setOrganizationName("Fluorine");
    app.setApplicationName("MoonLabelerDesktop");
    app.setApplicationDisplayName("MoonLabeler");
    app.setApplicationVersion(desktopVersion);
    QImageReader::setAllocationLimit(1250);
    protectSettingsFromWheel();
    QCommandLineParser cli;
    cli.setApplicationDescription("MoonLabeler · Lunar image registration and annotation");
    cli.addHelpOption();
    cli.addVersionOption();
    cli.addOption({"check","Verify the bundled data, image plugins, TLS and first window, then exit."});
    cli.addOption({"demo","Open the bundled sample."});
    cli.addOption({"export","Export a project or a registered photograph and exit.","out.png|out.svg"});
    cli.addOption({"utc","Automatically register a photo using the given ISO 8601 UTC timestamp.","date"});
    cli.addOption({"project","Save a copy of the registered project and exit.","out.moonlabel"});
    cli.addPositionalArgument("input","Photograph or .moonlabel project.","[input]");
    cli.process(app);
    const bool batch = cli.isSet("check") || cli.isSet("export") || cli.isSet("project");
    try {
        registerLabelFonts();
        const auto inputs = cli.positionalArguments();
        const bool demo = cli.isSet("demo") || cli.isSet("check");
        if (inputs.size()>1 || (demo && !inputs.isEmpty())) fail("Supply one input.");
        auto input = demo ? resource("demo.moonlabel") : inputs.value(0);
        if (cli.isSet("export") || cli.isSet("project")) {
            if (input.isEmpty()) fail("Supply a photograph, a project, or --demo.");
            const auto out = cli.value("export");
            if (cli.isSet("export") && !out.endsWith(".png",Qt::CaseInsensitive) && !out.endsWith(".svg",Qt::CaseInsensitive))
                fail("Expected a .png or .svg filename.");
            if (cli.isSet("project") && !cli.value("project").endsWith(".moonlabel",Qt::CaseInsensitive))
                fail("Expected a .moonlabel filename.");
            for (auto name : {"export","project"})
                if (cli.isSet(name) && QFileInfo::exists(cli.value(name))) fail("Output already exists: " + cli.value(name));
            Catalog catalog;
            loadCachedCatalog(catalog);
            const bool saved = input.endsWith(".moonlabel",Qt::CaseInsensitive);
            Project p = saved ? Project::load(input) : Project::photo(input);
            // Match the names the window chooses for a new photo.
            if (!saved && preferences::language()=="zh_TW") p.setStyle("language","双语（繁体）");
            if (cli.isSet("utc")) {
                const auto dt = QDateTime::fromString(cli.value("utc"),Qt::ISODate);
                if (!dt.isValid() || dt.timeSpec()==Qt::LocalTime) fail("UTC must include a time zone, e.g. 2026-09-26T12:00:00Z.");
                if (p.camera && dt!=QDateTime::fromString(p.json.value("utc").toString(),Qt::ISODate))
                    p.invalidateRegistration(true);
                p.json["utc"] = dt.toUTC().toString(dt.time().msec() ? Qt::ISODateWithMs : Qt::ISODate);
                const auto solution = recognize(p,catalog,makeTask().get());
                p.acceptRecognition(solution,catalog);
            }
            if (!p.camera) fail("Missing calibration. Supply --utc to register the photo.");
            Scene scene;
            if (cli.isSet("export") || p.style()["crater_outline_shape"]=="terrain" ||
                (p.json["projection_surface"]=="terrain" && p.json["annotation_relief"].toObject().isEmpty())) {
                scene.rebuild(p,catalog);
                scene.saveRims(p);
            }
            if (cli.isSet("project")) p.save(cli.value("project"));
            if (cli.isSet("export")) {
                if (out.endsWith(".png",Qt::CaseInsensitive)) scene.exportPng(out);
                else scene.exportSvg(out);
            }
            return 0;
        }
        if (cli.isSet("utc")) fail("Use --utc with --project or --export.");
        Window window;
        if (!batch) window.show();
        if (!input.isEmpty()) {
            if (!batch) window.openInteractive(input);
            else if (!window.open(input)) return 1;
        }
        if (cli.isSet("check")) {
            window.show();
            const auto formats=QImageReader::supportedImageFormats();
            if (!formats.contains("tiff") || !formats.contains("jpeg")) fail("Missing JPEG or TIFF support.");
            if (!QSslSocket::supportsSsl()) fail("Missing TLS backend.");
            if (!QFileInfo::exists(resource("LDEM_16.IMG"))) fail("Missing lunar elevation data.");
            ephemeris(window.document());
            QTimer::singleShot(150,&window,[&]{
                const bool ready = window.isVisible() && window.windowHandle()->isExposed()
                    && window.document().camera && !window.view().labels.isEmpty()
                    && !window.grab().isNull();
                app.exit(ready ? 0 : 1);
            });
        }
        return app.exec();
    } catch (const std::exception &error) {
        qCritical("%s",error.what());
        if (!batch) QMessageBox::critical(nullptr,"MoonLabeler",QString::fromUtf8(error.what()));
        return 1;
    }
}
