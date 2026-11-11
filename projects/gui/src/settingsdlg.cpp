#include "settingsdlg.h"
#include "ui_settingsdlg.h"

#include "positioninfo.h"
#include "gamemanager.h"
#include "cutechessapp.h"

#include <QShowEvent>
#include <QSettings>
#include <QFileDialog>
#include <QDir>
#include <QTimer>

#include <filesystem>
#include <thread>
#include <cmath>
#include <map>

namespace fs = std::filesystem;


SettingsDialog::SettingsDialog(QWidget* parent)
	: QDialog(parent),
	  ui(new Ui::SettingsDialog)
{
	ui->setupUi(this);
	setWindowFlags(windowFlags() & ~Qt::WindowContextHelpButtonHint);

	readSettings();

	fs::path path_exe = QDir::toNativeSeparators(QCoreApplication::applicationDirPath()).toStdString();
	fs::path path_engines = path_exe / "engines";
	ui->m_enginePath->setText(QDir::toNativeSeparators(QString::fromStdString(path_engines.generic_string())));
	ui->m_egtbPath->setText(QDir::toNativeSeparators(QString::fromStdString((path_exe / "EGTB").generic_string())));
	ui->m_WatkinsPath->setText(QDir::toNativeSeparators(QString::fromStdString((path_exe / "Watkins").generic_string())));
	if (!variant::HAS_WATKINS) {
		for (QWidget* w : std::initializer_list<QWidget*>{ ui->label_3, ui->m_WatkinsPath, ui->groupBox_moveOrder, ui->m_showWatkinsForOpponent })
			w->setVisible(false);
	}

	std::list<std::string> filenames;
	for (const auto& entry : fs::directory_iterator(path_engines))
	{
		if (entry.is_regular_file())
		{
			const auto& path = entry.path();
#ifdef WIN32
			std::string extension = path.extension().generic_string();
			if (extension != ".exe")
				continue;
#endif
			filenames.push_back(path.filename().generic_string());
		}
	}
	QSettings s;
	s.beginGroup("engine");
	std::string engine_name = s.value("filename", "NO").toString().toStdString();
	if (engine_name == "NO") {
		engine_name = (filenames.size() == 1) ? filenames.front() : "";
		QSettings().setValue("engine/filename", QString::fromStdString(engine_name));
	}
	auto layout = ui->m_engines->layout();
	QLayoutItem* item;
	while ((item = layout->takeAt(0)) != 0)
	{
		auto widget = item->widget();
		if (widget)
			widget->setParent(nullptr);
		delete item;
	}
	auto no_engine = new QRadioButton("No engine", ui->m_engines);
	layout->addWidget(no_engine);
	if (engine_name.empty())
		no_engine->setChecked(true);
	connect(no_engine, &QRadioButton::toggled, this, 
		[=](bool flag) { 
			if (flag)
				onEngineChanged(""); 
		}
	);
	for (auto& name : filenames)
	{
		auto radio_button = new QRadioButton(QString::fromStdString(name), ui->m_engines);
		layout->addWidget(radio_button);
		if (name == engine_name)
			radio_button->setChecked(true);
		connect(radio_button, &QRadioButton::toggled, this, 
			[=](bool flag) { 
				if (flag)
					onEngineChanged(radio_button->text()); 
			}
		);
	}

	/// Engine settings
	ui->m_hashSize->setValue(s.value("hash", 1.0).toDouble());
	connect(ui->m_hashSize, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
	    [=](double val) {
			QSettings().setValue("engine/hash", val);
		    emit engineHashChanged(static_cast<int>(val * 1024));
		}
	);
	ui->m_numThreads->setValue(s.value("threads", 2).toInt());
	connect(ui->m_numThreads, qOverload<int>(&QSpinBox::valueChanged), this,
	    [=](int val)
	    {
		    QSettings().setValue("engine/threads", val);
		    emit engineNumThreadsChanged(val);
	    }
	);
	s.endGroup();

	auto num_threads = std::thread::hardware_concurrency();
	ui->m_infoThreads->setText(tr("Recommended value: %1 thread%2\n*Your CPU supports%3 %1 thread%2")
	                               .arg(num_threads)
	                               .arg(num_threads == 1 ? "" : "s")
	                               .arg(num_threads == 1 ? "" : " up to"));
	size_t total_memory = get_total_memory();
	if (total_memory > 0) {
		double total_memory_GB = static_cast<double>(total_memory / (1024 * 1024)) / 1024;
		double recommended_GB = (total_memory_GB >= 30.0) ? std::round(total_memory_GB - 7.0) : (total_memory_GB > 4.5) ? total_memory_GB - 4.0 : 0.5;
		if (total_memory_GB < 30.0 && abs(std::round(recommended_GB) - recommended_GB) < (total_memory_GB - 6.0) / 12)
			recommended_GB = std::round(recommended_GB);
		ui->m_infoRAM->setText(tr("Recommended value: %1 GB\n*Your system has %2 GB").arg(recommended_GB, 0, 'f', 1).arg(total_memory_GB, 0, 'f', 1));
	}

	/// General settings
	s.beginGroup("solver");
	ui->m_bookCache->setValue(s.value("book_cache", 1.0).toDouble());
	connect(ui->m_bookCache, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
		[=](double val)
		{
			QSettings().setValue("solver/book_cache", val);
			emit bookCacheChanged(static_cast<int>(val * 1024));
		}
	);

	auto set_label = [](QLabel* label, int val)
	{
		auto frequency = value_to_frequency(val);
		label->setText( (frequency == UpdateFrequency::never)        ? "   Never    "
		              : (frequency == UpdateFrequency::infrequently) ? "Infrequently"
		              : (frequency == UpdateFrequency::frequently)   ? " Frequently "
		              : (frequency == UpdateFrequency::always)       ? "   Always   "
		                                                             : "  Standard  ");
	};
	int board_update = s.value("board_update", (int)UpdateFrequency::standard).toInt();
	ui->m_slider_BoardUpdate->setValue(board_update);
	set_label(ui->m_label_BoardUpdate, board_update);
	connect(ui->m_slider_BoardUpdate, &QSlider::valueChanged, this,
	        [&](int val)
	        {
		        QSettings().setValue("solver/board_update", val);
		        set_label(ui->m_label_BoardUpdate, val);
		        emit boardUpdateFrequencyChanged(value_to_frequency(val));
	        }
	);

	int log_update = s.value("log_update", (int)UpdateFrequency::standard).toInt();
	ui->m_slider_LogUpdate->setValue(log_update);
	set_label(ui->m_label_LogUpdate, log_update);
	connect(ui->m_slider_LogUpdate, &QSlider::valueChanged, this,
	        [&](int val)
	        {
		        QSettings().setValue("solver/log_update", val);
		        set_label(ui->m_label_LogUpdate, val);
		        emit logUpdateFrequencyChanged(value_to_frequency(val));
	        });

	ui->m_maxLinesPerMateSpin->setMaxValueText(tr("All")); // ALL_MAX_LINES_PER_MATE
	ui->m_maxLinesPerMateSpin->setValue(s.value("max_lines_per_mate", DEFAULT_MAX_LINES_PER_MATE).toInt());
	connect(ui->m_maxLinesPerMateSpin, qOverload<int>(&QSpinBox::valueChanged), this,
		[=](int val)
		{
			QSettings().setValue("solver/max_lines_per_mate", val); // used from the next run
		}
	);

	SolverMoveOrder move_order = value_to_move_order(s.value("move_order", (int)SolverMoveOrder::Default).toInt());
	std::map<SolverMoveOrder, QRadioButton*> radio_MoveOrder = {
		{ SolverMoveOrder::Default,         ui->m_radio_moveOrder_Default         },
		{ SolverMoveOrder::EasyToDifficult, ui->m_radio_moveOrder_EasyToDifficult },
		{ SolverMoveOrder::DifficultToEasy, ui->m_radio_moveOrder_DifficultToEasy } };
	radio_MoveOrder[move_order]->setChecked(true);
	for (auto& [order, radio] : radio_MoveOrder) {
		connect(radio, &QRadioButton::toggled, this,
				[=](int flag)
				{
			        if (!flag)
				        return;
			        QSettings().setValue("solver/move_order", (int)order);
			        emit solverMoveOrderChanged(order);
				});
	}
	s.endGroup();

	/// UI
	connect(ui->m_showBoard, &QCheckBox::toggled,
		this, [=](bool checked) {
			QSettings().setValue("ui/show_board", checked);
			emit showBoardChanged(checked);
		}
	);

	connect(ui->m_highlightLegalMovesCheck, &QCheckBox::toggled,
		this, [=](bool checked) {
			QSettings().setValue("ui/highlight_legal_moves", checked);
		}
	);

	connect(ui->m_showMoveArrowsCheck, &QCheckBox::toggled, this, 
		[=](bool checked) {
			QSettings().setValue("ui/show_move_arrows", checked);
		}
	);

	connect(ui->m_showCurrentLineCheck, &QCheckBox::toggled, this, 
		[=](bool checked) {
			QSettings().setValue("ui/show_current_line", checked);
			emit showCurrentLineChanged(checked);
		}
	);

	connect(ui->m_showWatkinsForOpponent, &QCheckBox::toggled, this, 
		[=](bool checked) {
			QSettings().setValue("ui/show_Watkins_for_opponent", checked);
		}
	);

	connect(ui->m_lowerLevel, &QCheckBox::toggled, this, 
		[=](bool checked) {
			QSettings().setValue("solutions/auto_lower_level", checked);
		}
	);

	connect(ui->m_finalAssembly, &QCheckBox::toggled, this,
		[=](bool checked) {
			QSettings().setValue("solutions/final_assembly", checked);
		}
	);

	connect(ui->m_researchAfterSubtree, &QCheckBox::toggled, this,
		[=](bool checked) {
			QSettings().setValue("solutions/research_after_subtree", checked);
		}
	);

	connect(ui->m_clearLogWhenAutoStarted, &QCheckBox::toggled, this, 
		[=](bool checked) {
			QSettings().setValue("solutions/clear_log_when_Auto_started", checked);
		}
	);

	connect(ui->m_logTranspositions, &QCheckBox::toggled, this, 
		[=](bool checked) {
			QSettings().setValue("solutions/log_transpositions", checked);
		}
	);

	connect(ui->m_showDebugInfo, &QCheckBox::toggled, this,
		[=](bool checked) {
			QSettings().setValue("solutions/show_debug_info", checked);
			emit showDebugInfoChanged(checked);
		}
	);

	connect(ui->m_generatePartialBooks, &QCheckBox::toggled, this,
		[=](bool checked) {
			QSettings().setValue("solutions/generate_partial_books", checked);
		}
	);

	connect(ui->m_openLastSolution, &QCheckBox::toggled,
		this, [=](bool checked) {
			QSettings().setValue("solutions/open_last_solution", checked);
		}
	);

	connect(ui->m_moveAnimationSpin, static_cast<void (QSpinBox::*)(int)>(&QSpinBox::valueChanged),
		this, [=](int value)
	{
		QSettings().setValue("ui/move_animation_duration", value);
	});

	QDir resources(":/styles/");
	QStringList styles = resources.entryList(QStringList("*.qss"));
	for (auto& style : styles)
	{
		if (style.endsWith(".qss"))
			style = style.left(style.length() - 4);
	}
	ui->m_comboStyle->clear();
	ui->m_comboStyle->addItems(styles);
	QString style = QSettings().value("ui/theme", QString()).toString();
	if (style.endsWith(".qss"))
	{
		int i = ui->m_comboStyle->findText(style.left(style.length() - 4));
		if (i >= 0)
			ui->m_comboStyle->setCurrentIndex(i);
	}

	int font_size = QSettings().value("ui/font_size", 8).toInt();
	if (font_size <= 8)
		font_size = 8;
	ui->m_comboScale->setCurrentIndex((font_size - 8) / 2);
	connect(ui->m_comboStyle, &QComboBox::currentTextChanged, this, &SettingsDialog::onStylesChanged);
	connect(ui->m_comboScale, &QComboBox::currentTextChanged, this, &SettingsDialog::onScaleChanged);

	int tint = QSettings().value("ui/status_highlighting", 5).toInt();
	ui->m_slider_WinLossHighlighting->setValue(tint);
	connect(ui->m_slider_WinLossHighlighting, &QSlider::valueChanged, this, &SettingsDialog::onTintChanged);

	auto update_mate_accuracy_labels = [this](int value)
	{
		ui->m_label_MateSpeed->setText(tr("Speed %1%").arg(90 - 10 * value));
		ui->m_label_MateAccuracy->setText(tr("%1% Accuracy").arg(10 + 10 * value));
	};
	ui->m_slider_MateAccuracy->setMaximum(MAX_MATE_ACCURACY);
	ui->m_slider_MateAccuracy->setValue(QSettings().value("solutions/mate_accuracy", DEFAULT_MATE_ACCURACY).toInt());
	update_mate_accuracy_labels(ui->m_slider_MateAccuracy->value());
	connect(ui->m_slider_MateAccuracy, &QSlider::valueChanged, this,
		[=](int value)
		{
			QSettings().setValue("solutions/mate_accuracy", value);
			update_mate_accuracy_labels(value);
		}
	);

	// Shown as a multiple of the default (x1.0, x1.2, ..., x9.0) and infinity at the last position,
	// saved in seconds (infinity: INFINITE_EXTRA_ENGINE_TIME)
	constexpr static int EXTRA_TIME_STEP_PERCENT = 20;
	constexpr static int extra_time_step = DEFAULT_EXTRA_ENGINE_TIME * EXTRA_TIME_STEP_PERCENT / 100; // [s]
	constexpr static int infinite_pos = (MAX_EXTRA_ENGINE_TIME_PERCENT - 100) / EXTRA_TIME_STEP_PERCENT + 1;
	auto extra_engine_time = [](int value) {
		return value >= infinite_pos ? INFINITE_EXTRA_ENGINE_TIME : DEFAULT_EXTRA_ENGINE_TIME + extra_time_step * value;
	};
	auto extra_engine_time_text = [](int value) {
		if (value >= infinite_pos)
			return QString(QChar(0x221E)); // infinity
		return QString("%1%2").arg(QChar(0x00D7)).arg((100 + EXTRA_TIME_STEP_PERCENT * value) / 100.0, 0, 'f', 1);
	};
	ui->m_slider_ExtraEngineTime->setMaximum(infinite_pos);
	const auto& fm = ui->m_label_ExtraEngineTime->fontMetrics();
	ui->m_label_ExtraEngineTime->setMinimumWidth(std::max(fm.horizontalAdvance(extra_engine_time_text(infinite_pos - 1)),
	                                                      fm.horizontalAdvance(extra_engine_time_text(infinite_pos))));
	int saved_time = QSettings().value("solutions/extra_engine_time", DEFAULT_EXTRA_ENGINE_TIME).toInt();
	ui->m_slider_ExtraEngineTime->setValue(saved_time < 0 ? infinite_pos
	                                                      : std::min(infinite_pos - 1, (saved_time - DEFAULT_EXTRA_ENGINE_TIME + extra_time_step / 2) / extra_time_step));
	ui->m_label_ExtraEngineTime->setText(extra_engine_time_text(ui->m_slider_ExtraEngineTime->value()));
	connect(ui->m_slider_ExtraEngineTime, &QSlider::valueChanged, this,
		[=](int value)
		{
			QSettings().setValue("solutions/extra_engine_time", extra_engine_time(value));
			ui->m_label_ExtraEngineTime->setText(extra_engine_time_text(value));
		}
	);
}

SettingsDialog::~SettingsDialog()
{
	delete ui;
}

void SettingsDialog::showEvent(QShowEvent* event)
{
	onTintChanged(-1);
	QWidget::showEvent(event);
}

void SettingsDialog::onStylesChanged(QString styles)
{
	styles += ".qss";
	QSettings().setValue("ui/theme", styles);
	emit stylesChanged(styles);
	QTimer::singleShot(0, this, [this]() { onTintChanged(-1); });
}

void SettingsDialog::onScaleChanged(QString scale)
{
	int stretch = scale.left(3).toInt();
	int font_size = (stretch >= 25 && stretch < 1000) ? stretch * 2 / 25 : 8;
	QSettings().setValue("ui/font_size", font_size);
	emit fontSizeChanged(font_size);
}

void SettingsDialog::onEngineChanged(const QString& engine_name)
{
	QSettings s;
	s.beginGroup("engine");
	QString prev_filename = s.value("filename").toString();
	if (engine_name == prev_filename)
		return;
	s.setValue("filename", engine_name);
	emit engineChanged(engine_name);
}

void SettingsDialog::readSettings()
{
	QSettings s;

	s.beginGroup("ui");
	ui->m_showBoard->setChecked(s.value("show_board", true).toBool());
	ui->m_highlightLegalMovesCheck->setChecked(s.value("highlight_legal_moves", true).toBool());
	ui->m_showMoveArrowsCheck->setChecked(s.value("show_move_arrows", true).toBool());
	ui->m_showCurrentLineCheck->setChecked(s.value("show_current_line", true).toBool());
	ui->m_moveAnimationSpin->setValue(s.value("move_animation_duration", 300).toInt());
	ui->m_showWatkinsForOpponent->setChecked(s.value("show_Watkins_for_opponent", true).toBool());
	s.endGroup();

	s.beginGroup("solutions");
	ui->m_lowerLevel->setChecked(s.value("auto_lower_level", false).toBool());
	ui->m_finalAssembly->setChecked(s.value("final_assembly", false).toBool());
	ui->m_researchAfterSubtree->setChecked(s.value("research_after_subtree", true).toBool());
	ui->m_clearLogWhenAutoStarted->setChecked(s.value("clear_log_when_Auto_started", true).toBool());
	ui->m_logTranspositions->setChecked(s.value("log_transpositions", true).toBool());
	ui->m_showDebugInfo->setChecked(s.value("show_debug_info", false).toBool());
	ui->m_generatePartialBooks->setChecked(s.value("generate_partial_books", false).toBool());
	ui->m_openLastSolution->setChecked(s.value("open_last_solution", true).toBool());
	s.endGroup();
}

void SettingsDialog::onTintChanged(int value)
{
	auto bkg_color_style = [](const QColor& bkg)
	{
		return QString("background-color: rgba(%1, %2, %3, %4);").arg(bkg.red()).arg(bkg.green()).arg(bkg.blue()).arg(bkg.alpha());
	};
	if (value < 0)
		value = ui->m_slider_WinLossHighlighting->value();
	else
		QSettings().setValue("ui/status_highlighting", value);
	ui->m_label_WinLossHighlighting->setText(QString("%1").arg(value, 2, 10, QChar(' ')));
	auto win = palette().color(QWidget::backgroundRole());
	auto loss = win;
	loss.setRed(loss.red() + 4 * value);
	win.setGreen(win.green() + 4 * value);
	ui->m_widget_WinHighlighting->setStyleSheet(bkg_color_style(win));
	ui->m_widget_LossHighlighting->setStyleSheet(bkg_color_style(loss));
}
