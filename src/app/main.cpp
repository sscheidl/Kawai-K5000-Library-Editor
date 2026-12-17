// K5000 Librarian - desktop entry point.

#include "Convert.h"
#include "MainWindow.h"
#include "Theme.h"

#include <QApplication>

int main(int argc, char** argv) {
    QApplication application(argc, argv);
    QApplication::setApplicationName(QStringLiteral("K5000 Librarian"));
    QApplication::setApplicationVersion(QStringLiteral(K5000_VERSION));
    QApplication::setOrganizationName(QStringLiteral("K5000Librarian"));
    k5000::gui::theme::apply(application);

    k5000::gui::MainWindow window;
    window.show();

    // Files and folders named on the command line (or dropped on the
    // executable) are imported like any other. They are only ever read.
    const QStringList arguments = QApplication::arguments().mid(1);
    if (!arguments.isEmpty()) {
        window.controller().startImport(arguments);
    }
    return QApplication::exec();
}
