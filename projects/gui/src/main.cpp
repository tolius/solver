// modified: Tolius, 2024.

/*
    This file is part of Cute Chess.
    Copyright (C) 2008-2018 Cute Chess authors

    Cute Chess is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 3 of the License, or
    (at your option) any later version.

    Cute Chess is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with Cute Chess.  If not, see <http://www.gnu.org/licenses/>.
*/

#include "cutechessapp.h"
#include "busywindow.h"

#include "board/genericmove.h"
#include "board/move.h"
#include "board/side.h"
#include "board/result.h"
//#include "moveevaluation.h"
#include "tb/bitboard.h"
#include "tb/endgame.h"
#include "tb/position.h"
#include "tb/search.h"
#include "tb/thread.h"
#include "tb/tt.h"
#include "tb/uci.h"
#include "tb/syzygy/tbprobe.h"

#include <QDir>
#include <QLockFile>
#include <QLoggingCategory>
#include <QTextStream>
#include <QStringList>
#include <QMetaType>
#include <QTranslator>
#include <QSysInfo>
#include <cstdlib>

#include <variant.h>

namespace PSQT {
	void init();
}

// Lets one instance (of the variant) run at a time. Loading and closing a big solution take long,
// with no main window; a second instance started meanwhile would merge and rewrite the same
// solution files. Returns false if the user didn't want to wait for the other instance.
static bool lockInstance(CuteChessApplication& app)
{
	static QLockFile* lock = nullptr;
	QString path = QDir(app.configPath()).filePath(QString("%1.lock").arg(variant::APP_NAME));
	lock = new QLockFile(path);
	lock->setStaleLockTime(0); // the lock of a running instance never gets stale; of a crashed one it does
	if (!lock->tryLock(0))
	{
		if (lock->error() != QLockFile::LockFailedError) {
			qWarning("Could not create the lock file %s", qUtf8Printable(path));
			return true;
		}
		bool is_ok = BusyWindow::waitFor(
		    QObject::tr("Another instance of %1 is running or still closing.\n\nWaiting for it to finish...")
		        .arg(variant::APP_NAME),
		    []() { return lock->tryLock(100); });
		if (!is_ok)
			return false;
	}
	// Released at exit: after the main window and the solution data are freed (not when main() returns)
	std::atexit([]() { lock->unlock(); });
	return true;
}


int main(int argc, char* argv[])
{
	// Register types for signal / slot connections
	qRegisterMetaType<Chess::GenericMove>("Chess::GenericMove");
	qRegisterMetaType<Chess::Move>("Chess::Move");
	qRegisterMetaType<Chess::Side>("Chess::Side");
	qRegisterMetaType<Chess::Result>("Chess::Result");
	//qRegisterMetaType<MoveEvaluation>("MoveEvaluation");

	CommandLine::init(argc, argv);
	UCI::init(Options);
	Tune::init();
	PSQT::init();
	Bitboards::init();
	Position::init();
	Bitbases::init();
	Endgames::init();
	Threads.set(size_t(Options["Threads"]));
	Search::clear(); // After threads are up

	QLoggingCategory::defaultCategory()->setEnabled(QtDebugMsg, true);

	CuteChessApplication app(argc, argv);

	QTranslator translator;
	translator.load(QLocale(), "cutechess", "_", "translations", ".qm");
	app.installTranslator(&translator);

	QStringList arguments = app.arguments();
	arguments.takeFirst(); // application name

	// Use trivial command-line parsing for now
	QTextStream out(stdout);
	while (!arguments.isEmpty())
	{
		if (arguments.first() == QLatin1String("-v") ||
			arguments.first() == QLatin1String("--version"))
		{
			out << "Solver " << SOLVER_VERSION << "\n";
			out << "Using Cute Chess " << CUTECHESS_VERSION << '\n';
			out << "Using Qt version " << qVersion() << '\n';
			out << "Running on " << QSysInfo::prettyProductName();
			out << "/" << QSysInfo::currentCpuArchitecture() << '\n' << '\n';
			out << "Copyright (C) 2024 Tolius" << '\n';
			out << "This is free software; see the source for copying ";
			out << "conditions.  There is NO" << '\n' << "warranty; not even for ";
			out << "MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.";
			out << '\n' << '\n';

			return 0;
		}
		else
		{
			out << "Unknown argument: " << arguments.first() << '\n';
		}
		arguments.takeFirst();
	}
	if (!lockInstance(app)) {
		BusyWindow::hideWindow();
		return 0;
	}
	BusyWindow::showMessage(QObject::tr("Starting %1...").arg(variant::APP_NAME)); // closed when the main window is shown
	app.newDefaultGame();
	int ret = app.exec();
	BusyWindow::hideWindow();
	return ret;

	Threads.set(0);
}
