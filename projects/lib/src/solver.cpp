#include "solver.h"
#include "solutionbook.h"
#include "board/board.h"
#include "board/boardfactory.h"
#include "board/move.h"
#include "tb/egtb/tb_reader.h"
#include "moveevaluation.h"

#include <QTimer>
#include <QFile>
#include <QFileInfo>
#include <QDateTime>

#include <stdexcept>
#include <thread>
#include <algorithm>
#include <fstream>
#include <set>
#include <map>

using namespace std;
using namespace std::chrono;

constexpr static qint16 DRAW_EG = 0; // = FAKE_DRAW_SCORE

constexpr static auto UPDATE_PERIOD = 70ms;
constexpr static auto MAX_SLEEP_TIME = 50ms;


SolverState::SolverState(bool to_force_solver, int8_t alt_steps, int16_t score_to_beat)
	: to_force_solver(to_force_solver)
	, alt_steps(alt_steps)
	, num_winning_moves(0)
	, score_to_beat(score_to_beat)
	, score_to_skip(MATE_VALUE)
{}

bool SolverState::is_alt() const
{
	return alt_steps != NO_ALT_STEPS;
}


void SolverEvalResult::clear()
{
	data = nullptr;
}

bool SolverEvalResult::empty() const
{
	return !data;
}


Transposition::Transposition(quint32 num_nodes, MapT& sub_saved_positions, MapT& sub_trans_positions, qint16 score)
    : num_nodes(num_nodes)
	, sub_saved_positions(sub_saved_positions)
	, sub_trans_positions(sub_trans_positions)
	, score(score)
{}


Solver::Solver(std::shared_ptr<Solution> solution)
{
	sol = solution;
	limit_win = 30;
	set_mode(SolverMode::Standard);
	min_winning_sequence = 1;
	to_fix_engine_v0 = !true;
	force_cached_transpositions = true;
	s.min_score = -500;
	s.score_to_add_time = 1100;
	solver_score = 1400;
	min_diff_to_select_engine_move = 250;
	max_alt_steps = 3; // -1 to skip
	solver_stop_score = MATE_VALUE - 8;
	//to_recheck_solver = false;
	min_depth = (s.score_limit < MATE_VALUE - 10) ? 25 : 15;
	s.max_depth = 99; // 90
	s.multiPV_boost_depth = 20;
	s.multiPV_2_num = 18;
	// atomic: shorter multi-PV stages (many moves have high scores)
	s.multiPV_2_stop_time = ::variant::is_atomic ? 4 : int(s.std_engine_time * 0.10f);
	s.multiPV_stop_time = ::variant::is_atomic ? 8 : int(s.std_engine_time * 0.50f); // 20
	s.multiPV_stop_score = MATE_VALUE - 8;
	s.multiPV_threshold_time = 15;
	s.proof_time = 3;
	endgame5_score_limit = MATE_VALUE - limit_win; // -20  // MATE_VALUE - 0 --> to evaluate all known 5-men endgames
	to_recheck_endgames = false;
	rechecked_good_endgames = 0;
	is_solver_Watkins = ::variant::HAS_WATKINS;
	//use_extended_solution_first = true;
	to_save_extended_solution = true;
	to_copy_only_moves = true;
	to_save_only_moves = false;
	s.show_gui = true; //only_upper_level
	to_print_all_max = true; // = to_copy_solution;
	max_lines_per_mate = ALL_MAX_LINES_PER_MATE; // read in start()
	num_max_lines = 0;

	
	num_processed = 0;
	num_moves_from_solver = 0;
	num_evaluated_endgames = 0;
	num_warnings = 0;
	num_proofs = 0;
	num_proven_replies = 0;
	num_proof_replies = 0;
	num_proof_positions = 0;
	num_proof_positions_solved = 0;
	num_proven_moves = 0;
	num_suboptimal_warnings = 0;
	proof_engine_version = 0;
	is_solver_path = true;  // if false  --> see start()
	last_engine_key = 0;

	//tree = None
	num_new_moves = 0;

	/// State
	status = Status::idle;
	solver_session = make_shared<SolverSession>();
	init();
	tree.clear();
	tree.push_back(make_shared<SolverMove>());
	tree_state = SolverState();
	//our_color = board->sideToMove();
	timer_log_update.setSingleShot(true);
	connect(&timer_log_update, SIGNAL(timeout()), this, SLOT(onLogUpdate()));
	int log_update = QSettings().value("solver/log_update", (int)UpdateFrequency::standard).toInt();
	frequency_log_update = value_to_frequency(log_update);
	int order = QSettings().value("solver/move_order", (int)SolverMoveOrder::Default).toInt();
	move_order = value_to_move_order(order);
}

Solver::~Solver() 
{
	//emit AboutToQuit();
}

void Solver::init()
{
	board.reset(Chess::BoardFactory::create(::variant::NAME));
	board->setFenString(board->defaultFenString());
	for (const auto& move : sol->opening)
		board->makeMove(move);
	skip_branches.clear();
	for (const auto& branch_to_skip : sol->branchesToSkip)
	{
		size_t num_moves = 0;
		for (const auto& move : branch_to_skip.branch) {
			board->makeMove(move);
			num_moves++;
		}
		int16_t dist = max(0, branch_to_skip.score - board->plyCount() / 2);
		int16_t score = (branch_to_skip.score == 0) ? FAKE_DRAW_SCORE : static_cast<int16_t>(FAKE_MATE_VALUE - dist);
		skip_branches[board->key()] = score;
		while (num_moves--)
			board->undoMove();
	}
	our_color = board->sideToMove();
}

void Solver::set_mode(SolverMode mode)
{
	to_copy_solution = (mode == SolverMode::Copy_Watkins || mode == SolverMode::Copy_Watkins_Override || mode == SolverMode::Copy_Watkins_EG);
	to_allow_override_when_copying = (mode == SolverMode::Copy_Watkins_Override || mode == SolverMode::Copy_Watkins_EG);

	check_depth_limit = !to_copy_solution;
	// Final assembly: the saved moves are used without re-checking (e.g. to generate the book of a solved solution)
	is_final_assembly = QSettings().value("solutions/final_assembly", false).toBool();
	s.dont_lose_winning_sequence = !to_copy_solution && !is_final_assembly;
	s.to_reensure_winning_sequence = !to_copy_solution && !is_final_assembly;
	to_research_after_subtree = !to_copy_solution && !is_final_assembly
		&& QSettings().value("solutions/research_after_subtree", true).toBool();
	max_num_iterations = to_copy_solution ? 10'000'000 : 100'000'000;
	to_save_null_in_extended_solution = to_copy_solution;
	to_save_endgames = false; // !only_upper_level // to_copy_solution
	to_update_max_only_when_finish = to_copy_solution;

	bool upper_level = !to_copy_solution;
	set_level(upper_level);
	evaluate_endgames = to_copy_solution ? (mode == SolverMode::Copy_Watkins_EG) : !upper_level;
}

void Solver::set_level(bool upper_level)
{
	only_upper_level = upper_level;

	sol->is_solver_upper_level = only_upper_level;
	s.score_limit = only_upper_level ? (MATE_VALUE - limit_win) : (MATE_VALUE - 0);
	score_hard_limit = only_upper_level ? (MATE_VALUE - 7) : (MATE_VALUE - 0);
	s.std_engine_time = ::variant::is_atomic ? 290 : 190;
	// The base of the time limits of saved moves (the setting "Extra engine time" changes only
	// the extra search time in Evaluation, so solved positions are not re-searched because of it)
	s.add_engine_time = DEFAULT_EXTRA_ENGINE_TIME;
	s.add_engine_time_to_ensure_winning_sequence = 5 * s.add_engine_time;
	s.max_search_time = (s.std_engine_time + s.add_engine_time + s.add_engine_time_to_ensure_winning_sequence);
	if (!to_copy_solution)
		evaluate_endgames = !upper_level;
}

std::shared_ptr<Solution> Solver::solution() const
{
	return sol;
}

const SolverSettings& Solver::settings() const
{
	return s;
}

bool Solver::isCurrentLine(pBoard pos) const
{
	return isCurrentLine(pos.get());
}

bool Solver::isCurrentLine(Chess::Board* pos) const
{
	return is_branch(board.get(), pos);
}

bool Solver::isCurrentBranch(pBoard pos) const
{
	return isCurrentBranch(pos.get());
}

bool Solver::isCurrentBranch(Chess::Board* pos) const
{
	return is_branch(pos, sol->opening, sol->branch);
}

void Solver::start(Chess::Board* new_pos, std::function<void(QString)> message, SolverMode mode)
{
	if (status != Status::idle) {
		message("It's already been started.");
		return;
	}

	if (new_pos && !isCurrentBranch(new_pos)) {
		message("You cannot start from a position that does not belong to the solution you have selected.\n\n"
		        "Either set a position that belongs to the current solution branch, or set a starting position on the board.");
		return;
	}

	if (mode == SolverMode::Copy_Watkins || mode == SolverMode::Copy_Watkins_Override || mode == SolverMode::Copy_Watkins_EG) {
		if (sol->Watkins.isEmpty() || sol->WatkinsStartingPly < 0) {
			message("Failed to start because no Watkins solution file is specified or the Watkins solution file does not contain data for the current opening.\n\n"
					"Please check the solution settings or re-run it in Auto mode.");
			return;
		}
		auto path_pos = sol->path(FileType_positions_upper);
		QFileInfo fi(path_pos);
		if (fi.size() > 2000) {
			message("Failed to start because the solution already contains engine-computed data.\n\n"
			        "Please create a new empty solution to replicate the Watkins solution.");
			return;
		}
	}

	shared_ptr<Chess::Board> start_pos(new_pos ? new_pos->copy() : nullptr);
	start(start_pos, message, mode, true);
}

void Solver::start(pBoard start_pos, std::function<void(QString)> message, SolverMode mode, bool upper_level)
{
	set_mode(mode);
	if (to_copy_solution)
		upper_level = false;
	if (only_upper_level != upper_level)
		set_level(upper_level);

	status = Status::solving;
	emit solvingStatusChanged();

	positions.clear();
	trans.clear();
	new_positions.clear();
	researched_positions.clear();
	failed_restores.clear();
	max_num_moves = 0;
	num_max_lines = 0;
	max_lines_per_mate = QSettings().value("solver/max_lines_per_mate", DEFAULT_MAX_LINES_PER_MATE).toInt();
	num_processed = 0;
	num_moves_from_solver = 0;
	num_evaluated_endgames = 0;
	num_warnings = 0;
	num_proofs = 0;
	num_proven_replies = 0;
	num_proof_replies = 0;
	num_proof_positions = 0;
	num_proof_positions_solved = 0;
	num_proven_moves = 0;
	num_suboptimal_warnings = 0;
	is_solver_path = true;
	num_new_moves = 0;
	bool is_ok = sol->mergeAllFiles();
	if (!is_ok) {
		message(QString("Error: Failed to merge files.\n\nSolving aborted."));
		status = Status::idle;
		emit solvingStatusChanged();
		return;
	}

	init(); //!! TODO: move (partially) to the constructor? Note: solution branch / branches to skip may be changed by the user
	QString sol_name = "1." + sol->nameToShow();
	int num_line_plies = 0;
	line_to_log.clear();
	t_log_update = steady_clock::now();
	t_gui_update = t_log_update;
	pMove t = tree.front();
	pMove last_parent;
	bool is_partial = false; // solving a sub-branch, not from the root of the solution
	try
	{
		QStringList san_moves;
		auto make_move = [&](Chess::Move move)
		{
			auto pgMove = OpeningBook::moveToBits(board->genericMove(move));
			for (auto& m : t->moves) {
				if (m->pgMove == pgMove) {
					QString san = board->moveString(move, Chess::Board::StandardAlgebraic);
					if (board->plyCount() % 2 == 0)
						san_moves.push_back(QString("%1.%2").arg(1 + board->plyCount() / 2).arg(san));
					else
						san_moves.push_back(san);
					last_parent = t;
					t = m;
					board->makeMove(move);
					return;
				}
			}
			QString msg = "Error: Failed to make a move.\n\nSolving aborted.";
			message(msg);
			throw runtime_error(msg.toStdString());
		};
		auto add_move = [&](Chess::Move move)
		{
			bool is_their_turn = (board->sideToMove() != our_color);
			if (is_their_turn)
			{
				if (!t->moves.empty()) {
					make_move(move);
					return;
				}
				auto legal_moves = board->legalMoves();
				assert(!legal_moves.isEmpty()); // otherwise it's a loss
				t->moves.resize(legal_moves.size());
				for (int i = 0; i < legal_moves.size(); i++)
					t->moves[i] = make_shared<SolverMove>(legal_moves[i], board);
				make_move(move);
			}
			else
			{
				auto pgMove = OpeningBook::moveToBits(board->genericMove(move));
				for (auto& m : t->moves) {
					if (m->pgMove == pgMove) {
						make_move(move);
						return;
					}
				}
				t->moves.clear();
				t->moves.push_back(make_shared<SolverMove>(pgMove));
				make_move(move);
			}
		};

		for (const auto& move : sol->branch)
			add_move(move);
		if (start_pos)
		{
			// Set initial moves
			auto& moves = start_pos->MoveHistory();
			for (int i = sol->opening.size() + sol->branch.size(); i < moves.size(); i++)
				add_move(moves[i].move);
			if (moves.size() > sol->opening.size() + sol->branch.size())
				num_line_plies = static_cast<int>(moves.size() - sol->opening.size() - sol->branch.size());
			// Check whether it's lower level
			if (!to_copy_solution && upper_level)
			{
				shared_ptr<Chess::Board> pos(start_pos->copy());
				for (int i = pos->MoveHistory().size() - 1; i >= sol->opening.size() + sol->branch.size(); i--)
				{
					if (pos->sideToMove() != our_color)
						continue;
					if (sol->bookEntry(pos, FileType_positions_lower) || sol->bookEntry(pos, FileType_alts_lower)) {
						set_level(false); // evaluate_endgames will also be updated
						break;
					}
					if (sol->bookEntry(pos, FileType_positions_upper) || sol->bookEntry(pos, FileType_alts_upper))
						break;
					pos->undoMove();
				}
			}
		}
		if (!san_moves.empty())
			sol_name = QString("%1 %2").arg(sol_name).arg(san_moves.join(' '));
		if (QSettings().value("solutions/clear_log_when_Auto_started", true).toBool())
			emit clearLog();
		emit Message(QString("Starting to solve %1 at the %2 level").arg(sol_name).arg(only_upper_level ? "UPPER" : "LOWER"), MessageType::bold);
		t_gui_update = steady_clock::now();
		qApp->processEvents();
		tree_state = SolverState(false);
		vector<pMove> tree_to_solve;
		if (start_pos && start_pos->sideToMove() != our_color) {
			if (!last_parent || board->MoveHistory().empty()) {
				QString msg = "Error: Failed to start from opponent's move.\n\nSolving aborted.";
				message(msg);
				throw runtime_error(msg.toStdString());
			}
			board->undoMove();
			t = last_parent;
		}
		t->clearData(true);
		is_partial = (board->MoveHistory().size() > sol->opening.size() + sol->branch.size());
		tree_to_solve.push_back(t);
		process_move(tree_to_solve, tree_state);
	}
	catch (stopProcessing e)
	{
		board.reset(Chess::BoardFactory::create(::variant::NAME));
		board->setFenString(board->defaultFenString());
		for (const auto& move : sol->opening)
			board->makeMove(move);
		for (const auto& move : sol->branch)
			board->makeMove(move);
		status = Status::idle;
	}
	catch (runtime_error e)
	{
		emit Message(e.what(), MessageType::error);
		emit Message("Due to the error, the app may not work properly. Please restart it.");
		status = Status::idle;
	}
	catch (exception e)
	{
		emit Message(QString("Error: %1").arg(e.what()), MessageType::error);
		emit Message("Due to the error, the app may not work properly. Please restart it.");
		status = Status::idle;
	}
	timer_log_update.stop();
	line_to_log.clear();
	emit Message(QString("Finishing solving %1 at the %2 level").arg(sol_name).arg(only_upper_level ? "UPPER" : "LOWER"), MessageType::bold);
	if (status != Status::solving) {
		emit solvingStatusChanged();
		return;
	}
	
	emit Message(QString("Success for %1:").arg(sol_name), MessageType::success);
	if (max_num_moves) // can be 0 if re-running while it's already solved
		emit Message(QString("Mate in #%1").arg(max_num_moves));
	qint16 mate_score = MATE_VALUE - t->score() - 1;
	int num_opening_moves = (sol->opening.size() + sol->branch.size() + num_line_plies + 1) / 2;
	emit Message(QString("Mate score %1 = %2 + %3").arg(num_opening_moves + mate_score).arg(num_opening_moves).arg(mate_score));
	emit Message(QString("Number of transpositions: %L1").arg(trans.size()));
	emit Message(QString("Number of solution moves: %L1").arg(num_moves_from_solver));
	emit Message(QString("Number of evaluated endgames: %L1").arg(num_evaluated_endgames));
	if (!only_upper_level) {
		emit Message(QString("Number of proofs: %L1, proven replies: %L2 of %L3, proof positions: %L4")
		                 .arg(num_proofs)
		                 .arg(num_proven_replies)
		                 .arg(num_proof_replies)
		                 .arg(num_proof_positions));
		emit Message(QString("Number of proven moves: %L1").arg(num_proven_moves));
		if (num_proof_positions_solved)
			emit Message(QString("Number of positions proven after they had been solved: %L1, hidden warnings about longer lines: %L2")
			                 .arg(num_proof_positions_solved)
			                 .arg(num_suboptimal_warnings));
	}
	emit Message(QString("Number of warnings: %L1").arg(num_warnings));

	// Lines longer than their proofs: a re-run uses the proofs, so the book would be replaced anyway.
	bool to_rerun = !only_upper_level && num_suboptimal_warnings > 0;
	bool is_created = false;
	if (to_rerun)
		emit Message("Some lines are longer than proven: shorter proofs were found for positions that had already been solved. "
		             "The book is not generated. Re-run the lower level to use the proofs (the proven positions don't need the engine).",
		             MessageType::bold);
	else if (is_partial && !QSettings().value("solutions/generate_partial_books", false).toBool())
		emit Message("The book is not generated because a sub-branch was solved (see \"Generate partial books\" in the settings).", MessageType::bold);
	else
		is_created = create_book(t, num_opening_moves);
	bool is_merged = sol->mergeAllFiles();
	if (is_created && is_merged)
		emit Message(QString("Book generation completed for %1.").arg(sol_name), MessageType::success);

	auto stop_solving = [this]()
	{
		status = Status::idle;
		init();
		emit solvingStatusChanged();
	};

	bool do_lower_level = QSettings().value("solutions/auto_lower_level", false).toBool();
	if (!only_upper_level || !do_lower_level) {
		stop_solving();
		return;
	}
	if (num_new_moves) {
		stop_solving();
		emit Message("You can re-run it to proceed solving at the lower level. "
			"However, it makes sense to first improve and verify the generated solution "
			"and only then continue at the lower level.");
		return;
	}
	if (is_created)
		sol->loadBook(true);
	start(start_pos, message, mode, false);
}

void Solver::stop()
{
	if (status != Status::postprocessing)
		status = Status::idle;
}

bool Solver::save(pBoard pos, Chess::Move move, std::shared_ptr<SolutionEntry> data, bool is_only_move, bool is_multi_pos)
{
	if (!pos)
		return false;
	// A move saved at the lower level: the upper level's entry gets the shorter mate too
	auto update_upper_level = [&]() {
		if (only_upper_level || is_multi_pos || !data || move.isNull() || pos->sideToMove() != our_color)
			return;
		auto upper_entry = sol->bookEntry(pos, FileType_positions_upper);
		if (upper_entry && data->score() > WIN_THRESHOLD && data->score() > upper_entry->score())
			sol->addToBook(pos, *data, FileType_positions_upper);
	};
	bool is_waiting = (status == Status::waitingEval) && (pos->key() == board->key());
	if (is_waiting && !is_multi_pos)
	{
		update_upper_level();
		process(pos, move, data, is_only_move);
		return true;
	}

	if (!data
		|| pos->sideToMove() != our_color
		|| move.isNull()
		|| !isCurrentBranch(pos))
		return false;
	update_upper_level();

	auto type = is_multi_pos ? (only_upper_level ? FileType_multi_upper : FileType_multi_lower)
	                         : (only_upper_level ? FileType_positions_upper : FileType_positions_lower);
	if (!is_multi_pos) {
		auto old_entry = sol->bookEntry(pos, type);
		if (old_entry && old_entry->version() != 0) {
			quint32 t = max(old_entry->time(), data->time());
			data->learn = (data->learn & 0x0000FFFF) | (t << 16);
			if (old_entry->depth() <= REAL_DEPTH_LIMIT && old_entry->pgMove == data->pgMove) {
				quint32 d = max(old_entry->depth(), data->depth());
				data->learn = (data->learn & 0xFFFFFF00) | d;
			}
		}
	}
	sol->addToBook(pos, *data, type);
	return false;
}

void Solver::saveOverride(Chess::Board* pos, std::shared_ptr<SolutionEntry> data)
{
	if (!pos || !isCurrentBranch(pos))
		return;

	const auto& moves = pos->MoveHistory();
	auto move = moves.back().move;
	if (move.isNull() || pos->sideToMove() == our_color)
		return;

	auto type = only_upper_level ? FileType_alts_upper : FileType_alts_lower;
	auto other_type = only_upper_level ? FileType_alts_lower : FileType_alts_upper;
	pos->undoMove();
	auto pgMove = OpeningBook::moveToBits(pos->genericMove(move));
	auto other_entry = sol->bookEntry(pos, other_type);
	pos->makeMove(move);
	if (data) {
		data->pgMove = pgMove;
		if (data->score() < FORCED_MOVE)
			data->weight = FORCED_MOVE;
	}
	else {
		data = std::make_shared<SolutionEntry>(pgMove, FORCED_MOVE, static_cast<quint32>(MANUAL_VALUE));
	}
	data->learn |= OVERRIDE_MASK;

	auto prev_key = moves.back().key;
	bool is_waiting = (status == Status::waitingEval) && (prev_key == board->key());
	if (is_waiting)
		eval_result = { data, move, false };

	sol->addToBook(prev_key, *data, type);
	// The newest override is used at both levels: each level reads its own alt file first
	if (other_entry && other_entry->is_overridden())
		sol->addToBook(prev_key, *data, other_type);
}

void Solver::process(pBoard pos, Chess::Move move, std::shared_ptr<SolutionEntry> data, bool is_only_move)
{
	if (status != Status::waitingEval
		|| !pos
		|| !data
		|| pos->sideToMove() != our_color
		|| move.isNull()
		|| !isCurrentLine(pos))
		return;

	eval_result = { data, move, is_only_move };
}

void Solver::processProof(const QStringList& lines, uint8_t engine_version)
{
	if (status != Status::waitingProof)
		return;

	proof_result = make_shared<QStringList>(lines);
	proof_engine_version = engine_version;
}

void Solver::process_move(std::vector<pMove>& tree, SolverState& info)
{
	if (status == Status::idle || status == Status::postprocessing)
		throw stopProcessing();
	if (tree.empty())
		throw runtime_error("Error: empty tree while processing.");
	pMove move = tree.back();
	if (!move)
		throw runtime_error("Error: null move while processing.");

	quint64 prev_key = last_engine_key;
	auto signal_new_data = [this, &prev_key](quint64 board_key) -> quint64 {
		if (prev_key != last_engine_key) {
			prev_key = last_engine_key;
			emit newDataEvaluated(board_key);
			return board_key;
		}
		return 0;
	};

	bool is_their_turn = (board->sideToMove() != our_color);
	if (::variant::is_atomic && is_their_turn)
	{
		// Atomic: the game ends right after our move (antichess: on our turn, see below).
		// Note: after an explosion the board can still list moves, so check the result first.
		auto result = board->result();
		if (result.winner() == our_color) {
			move->set_score(MATE_VALUE - 1);
			update_max_move(MATE_VALUE - board->plyCount() % 2); // as on our next turn
			return;
		}
		if (!result.isNone() && board->legalMoves().isEmpty()) {
			move->set_score(DRAW_EG); // stalemate
			return;
		}
	}
	if (is_their_turn)
	{
		int16_t worst_score = MATE_VALUE;
		bool is_worst_suboptimal = false; // all replies with the worst score are suboptimal
		bool is_worst_by_transposition = false; // all replies with the worst score are longer because of transpositions
		auto legal_moves = board->legalMoves();
		assert(!legal_moves.isEmpty()); // otherwise it's a loss
		if (move->moves.empty()) {
			move->moves.resize(legal_moves.size());
			bool is_filled = false;
			SolverMoveOrder order = !is_solver_path             ? SolverMoveOrder::Default
			    : (info.to_force_solver && info.alt_steps >= 0) ? SolverMoveOrder::DifficultToEasy
			                                                    : move_order;
			if (order != SolverMoveOrder::Default) {
				// Sort according to the existing solution
				auto esol_entries = sol->eSolutionEntries(board, false); // sorted from difficult to easy
				if (esol_entries.size() == legal_moves.size())
				{
					if (order == SolverMoveOrder::EasyToDifficult)
						reverse(esol_entries.begin(), esol_entries.end());
					vector<int> refs(legal_moves.size());
					list<int> all_moves;
					for (int i = 0; i < legal_moves.size(); i++)
						all_moves.push_back(i);
					for (size_t i = 0; i < esol_entries.size(); i++)
					{
						is_filled = false;
						for (auto it = all_moves.begin(); it != all_moves.end(); ++it)
						{
							int j = *it;
							if (legal_moves[j] == esol_entries[i].move(board)) {
								refs[i] = j;
								all_moves.erase(it);
								is_filled = true;
								break;
							}
						}
						if (!is_filled)
							break;
					}
					if (is_filled) {
						for (int i = 0; i < refs.size(); i++)
							move->moves[i] = make_shared<SolverMove>(legal_moves[refs[i]], board, move->score(), move->depth_time());
					}
				}
			}
			if (!is_filled) {
				for (int i = 0; i < legal_moves.size(); i++)
					move->moves[i] = make_shared<SolverMove>(legal_moves[i], board, move->score(), move->depth_time());
			}
		}
		move->size = 0;
		quint64 signal_key = 0;
		uint8_t num_winning_moves = info.num_winning_moves;
		for (auto& m : move->moves) {
			if (!m->is_solved()) {
				tree.push_back(m);
				board->makeMove(m->move(board));
				if (signal_key) {
					emit newDataEvaluated(signal_key);
					signal_key = 0;
				}
				process_move(tree, info);
				board->undoMove();
				tree.pop_back();
				m->set_solved();
				info.num_winning_moves = num_winning_moves;
				signal_key = signal_new_data(board->key());
			}
			move->size += m->size;
			if (m->score() < worst_score) {
				worst_score = m->score();
				is_worst_suboptimal = m->is_suboptimal;
				is_worst_by_transposition = m->is_longer_by_transposition;
			}
			else if (m->score() == worst_score) {
				if (!m->is_suboptimal)
					is_worst_suboptimal = false;
				if (!m->is_longer_by_transposition)
					is_worst_by_transposition = false;
			}
			if (info.is_alt() && info.alt_steps < 0)
				break;
		}
		if (signal_key) {
			emit newDataEvaluated(signal_key);
			signal_key = 0;
		}
		//assert(move->score() <= worst_score);
		bool is_worse_win = (move->score() != UNKNOWN_SCORE && move->score() > ABOVE_EG && move->score() > worst_score
		                     && !info.is_alt() && move->score() != FORCED_MOVE);
		if (is_worse_win && is_worst_suboptimal) {
			num_suboptimal_warnings++;
		}
		else if (is_worse_win) {
			QString move_stack = get_move_stack(board);
			emit_message(QString("...WORSE WIN %1! %2-->%3: Moves in %4")
			                .arg(move->score() - worst_score)
			                .arg(move->scoreText())
			                .arg(SolutionEntry::score2Text(worst_score))
			                .arg(move_stack),
				MessageType::std);
			//assert(move.score() <= worst_score + 1);  // error no greater than 1
		}
		move->set_score(worst_score);
		move->is_suboptimal = is_worst_suboptimal;
		move->is_longer_by_transposition = is_worst_by_transposition;
	}
	else
	{
		auto result = board->result();
		if (result.winner() == our_color) {
			move->set_score(MATE_VALUE - 1);
			update_max_move(MATE_VALUE);
		}
		else {
			if (info.is_alt()) {
				info.alt_steps += 1;
				assert(info.alt_steps <= max_alt_steps);
			}
			bool prev_is_solver_path = is_solver_path;
			assert(move->moves.size() <= 1);
			bool is_signal = false;
			if (move->moves.empty()) {
				analyse_position(*move, info);
				is_signal = signal_new_data(board->key());
				emit newDataEvaluated(board->key());
				if (!board->MoveHistory().empty())
					emit newDataEvaluated(board->MoveHistory().back().key);
			}
			if (move->moves.size() > 1)
				emit_message(QString("...TOO MANY MOVES: %1 in %2").arg(move->moves.size()).arg(get_move_stack(board, false, 400)), MessageType::warning);
			move->size = 1;
			for (auto& m : move->moves) {
				if (!is_stop_move(*m, info) && (!info.is_alt() || (info.alt_steps < max_alt_steps 
						&& (move->score() == UNKNOWN_SCORE || move->score() - info.alt_steps < info.score_to_skip)))) {
					tree.push_back(m);
					board->makeMove(m->move(board));
					process_move(tree, info);
					board->undoMove();
					tree.pop_back();
					if (!info.is_alt())
						update_existing(m);
				}
				move->size += m->size;
				m->set_solved();
				if (is_signal)
					emit newDataEvaluated(board->key());
				//assert (move->score() <= ABOVE_EG || move->score() <= m->score() - 1);
				bool is_not_best = (move->score() != UNKNOWN_SCORE
				                    && move->score() > ABOVE_EG
				                    && move->score() > m->score() - 1
				                    && !info.is_alt()
				                    && move->score() != FORCED_MOVE);
				if (is_not_best && m->is_suboptimal) {
					num_suboptimal_warnings++;
				}
				else if (is_not_best) {
					QString num_not_best = (m->score() > ABOVE_EG) ? QString::number(move->score() - (m->score() - 1)) : "!!";
					emit_message(QString("...NOT BEST %1 %2-->%3! %4 in %5")
					                .arg(num_not_best)
					                .arg(move->scoreText())
					                .arg(SolutionEntry::score2Text(m->score() - 1))
					                .arg(m->san(board))
					                .arg(get_move_stack(board)),
						MessageType::bold);
					//assert(move->score() <= m->score());  // error no greater than 1
					// Not searched again if the line is longer because of a transposition below (it's
					// re-searched there) or the engine has already failed to restore the expected mate here.
					auto it_failed = failed_restores.find(board->key());
					bool is_restore_failed = (it_failed != failed_restores.end() && it_failed->second >= move->score());
					if (!m->is_longer_by_transposition && !is_restore_failed)
						research_after_subtree(*move, *m, info, "subtree");
				}
				if (m->score() != FAKE_DRAW_SCORE)
					move->set_score(m->score() - 1);
				move->is_suboptimal = m->is_suboptimal;
				move->is_longer_by_transposition = m->is_longer_by_transposition;
			}
			//if (move->score() <= ABOVE_EG && s.score_limit == MATE_VALUE && info.alt_steps == NO_ALT_STEPS)
			//	emit_message(QString("...Not winning or just a transposition: %1 in %2").arg(move->move(board)).arg(get_move_stack(board)));
			is_solver_path = prev_is_solver_path;
			if (info.is_alt()) {
				if (move->score() != UNKNOWN_SCORE && move->score() - info.alt_steps < info.score_to_skip) //  && info.alt_steps == max_alt_steps)
					info.score_to_skip = move->score() - info.alt_steps;
				if (info.alt_steps == max_alt_steps && info.score_to_beat > ABOVE_EG
				    && (move->score() - max_alt_steps + 1 < info.score_to_beat
				        || (info.to_force_solver && move->score() - max_alt_steps + 1 == info.score_to_beat)))
					info.alt_steps = -1;
				else
					info.alt_steps -= 1;
			}
		}
	}
}

void Solver::update_existing(pMove& m)
{
	auto it_existing = positions.find(board->key());
	if (it_existing == positions.end())
		return;

	auto& bytes = it_existing->second;
	auto m_existing = SolverMove::fromBytes(bytes);
	if (m_existing->isNull())
		return;

	if (m->score() > m_existing->score()) {
		m_existing->set_score(m->score());
		bytes = m_existing->toBytes();
	}
	//else if (m->score() < m_existing->score()) {
	//	emit_message(QString("...Worse score after %1: %2-->%3: %4")
	//					.arg(m->san(board))
	//					.arg(m_existing->scoreText())
	//					.arg(m->scoreText())
	//					.arg(get_move_stack(board, false, 400)),
	//		MessageType::bold);
	//}
}

void Solver::analyse_position(SolverMove& move, SolverState& info)
{
	assert(move.moves.empty());
	shared_ptr<SolverMove> best_move;
	auto it_skip = skip_branches.find(board->key());
	if (it_skip != skip_branches.end())
	{
		trans.insert(board->key());
		move.set_score((it_skip->second == FAKE_DRAW_SCORE) ? FAKE_DRAW_SCORE : (it_skip->second - 1));
		// positions.add_existing(move, true);
	}
	else
	{
		best_move = get_existing(board);
		if (best_move)
		{
			// It's already analysed => don't search for transpositions.
			trans.insert(board->key());
			//update_max_move(best_move.score());  --> doesn't work because best_move was saved with the engine score, not the final score
			// A proof found a shorter mate after the position had been solved: the line is longer
			// than the proofs above expect (a re-run of the lower level uses the proof).
			if (!only_upper_level && !to_copy_solution) {
				auto proven = sol->bookEntry(board, FileType_positions_engine);
				move.is_suboptimal = proven && proven->score() > best_move->score();
			}
			// The position was solved earlier in this run, where a longer mate was enough. It isn't
			// searched again, so the line is longer than the move above expects.
			bool is_worst_trans = (move.score() != UNKNOWN_SCORE
			                       && move.score() > ABOVE_EG
			                       && move.score() > best_move->score() - 1
			                       && !info.is_alt()
			                       && move.score() != FORCED_MOVE);
			if (is_worst_trans && move.is_suboptimal) {
				num_suboptimal_warnings++;
			}
			else if (is_worst_trans) {
				QString num_worse = (best_move->score() > ABOVE_EG) ? QString::number(move.score() - (best_move->score() - 1)) : "!!";
				emit_message(QString("...Worse transp %1 %2-->%3! %4 in %5")
				                 .arg(num_worse)
				                 .arg(move.scoreText())
				                 .arg(SolutionEntry::score2Text(best_move->score() - 1))
				                 .arg(best_move->san(board))
				                 .arg(get_move_stack(board)),
				             MessageType::std);
				research_transposition(move, *best_move, info); // expects move.score()
				move.is_longer_by_transposition = true;
			}
			// Check repetition
			move.set_score(best_move->score() - 1);
			if (board->isRepetition(best_move->move(board))) {
				auto msg = QString("!!! Repetition %1: %2").arg(best_move->san(board)).arg(get_move_stack(board));
				throw runtime_error(msg.toStdString());
			}
		}
		else
		{
			// Engine, Solver
			find_solution(move, info, best_move);
		}
	}
	if (!info.is_alt())
	{
		num_processed++;
		if (frequency_log_update != UpdateFrequency::never)
		{
			constexpr static qint16 win_threshold = WIN_THRESHOLD - 1000;
			qint16 score = best_move ? best_move->score() : (move.score() + 1);
			qint16 win_len = (score >= WIN_THRESHOLD) ? score - board->plyCount() : score;
			if (line_to_log.empty()
			    || (win_len >= win_threshold && line_to_log.win_len <  win_threshold)
			    || (win_len >= win_threshold && line_to_log.win_len >= win_threshold && win_len <= line_to_log.win_len)
			    || (win_len <  win_threshold && line_to_log.win_len <  win_threshold && win_len >= line_to_log.win_len))
			{
				line_to_log.text = QString("%L1 #%2: %3  %4")
			                          .arg(num_processed)
			                          .arg(max_num_moves)
			                          .arg(get_move_stack(board, false))
			                          .arg(SolutionEntry::score2Text(score));
				line_to_log.win_len = win_len;
			}
			auto delay = log_update_time();
			auto now = steady_clock::now();
			auto elapsed = now - t_log_update;
			if (elapsed >= delay)
				onLogUpdate();
			else if (!timer_log_update.isActive())
				timer_log_update.start(duration_cast<milliseconds>(delay - elapsed));
		}
		if (num_processed > max_num_iterations) {
			QString msg = QString("Max num iterations reached: %1").arg(max_num_iterations);
			throw runtime_error(msg.toStdString());
		}
		update_gui();
	}
}

void Solver::find_solution(SolverMove& move, SolverState& info, pMove& best_move)
{
	shared_ptr<SolverMove> solver_move = is_solver_path ? get_solution_move() : nullptr;
	//if (!use_extended_solution_first && !solver_move && is_solver_path) {
	//	solver_move = get_esolution_move();
	//	if (solver_move && solver_move->isNull())
	//		solver_move = nullptr;
	//}
	shared_ptr<Position> position;
	shared_ptr<StateInfo> state;
	size_t num_pieces = board->numPieces();
	bool is_endgame = (num_pieces <= ::variant::TB_PIECES);
	if (!is_endgame && !to_copy_solution && num_pieces == ::variant::TB_PIECES + 1) {
		tie(position, state) = boardToPosition(board);
		is_endgame = is_endgame_available(position);
	}
	if (solver_move && info.to_force_solver && info.alt_steps < max_alt_steps && !is_endgame && num_pieces > ::variant::TB_PIECES + 1) {
		// By default we do not use the solver move if there's a chance that it will lead to a very difficult endgame (num pieces <= TB_PIECES + 1)
		best_move = get_saved();
		if (!best_move)
			best_move = solver_move;
	}
	else
	{
		// Endgame
		if (is_endgame) {
			list<SolverMove> endgame_moves;
			uint8_t tb_dtz;
			bool is_egtb_loaded = false;
			//if (to_save_endgames) {
			//	egtb_move = get_endgame_move();
			//	if egtb_move:
			//		val_dtz = egtb_move.time()
			//		endgame_moves = [egtb_move]
			//		is_egtb_loaded = True
			//}
			if (!is_egtb_loaded)
				tie(endgame_moves, tb_dtz) = get_endgame_moves(board, position, !to_copy_solution);
			if (tb_dtz != egtb::DTZ_NONE && tb_dtz >= egtb::DTZ_MAX) {
				QString msg = QString("No win ENDGAME: %1").arg(get_move_stack(board));
				if (to_copy_solution)
					emit_message(msg, MessageType::bold);
				else
					throw runtime_error(msg.toStdString());
			}
			if (endgame_moves.empty()) {
				QString msg = QString("No ENDGAME moves: %1").arg(get_move_stack(board));
				if (to_copy_solution) {
					emit_message(msg, MessageType::warning);
					endgame_moves.emplace_back(Chess::Move(), board, DRAW_EG, egtb_version());
				}
				else {
					throw runtime_error(msg.toStdString());
				}
			}
			// From multiple best moves, select already existing one
			if (endgame_moves.size() == 1) {
				best_move = make_shared<SolverMove>(endgame_moves.front());
			}
			else
			{
				SolverMove* m_best = nullptr;
				qint16 min_score = 1000;
				for (auto& m : endgame_moves)
				{
					board->makeMove(m.move(board));
					size_t num_new_positions = 0;
					for (auto& move_j : board->legalMoves()) {
						board->makeMove(move_j);
						if (!get_existing(board))
							num_new_positions++;
						board->undoMove();
					}
					board->undoMove();
					if (num_new_positions < min_score) {
						min_score = num_new_positions;
						m_best = &m;
					}
				}
				best_move = make_shared<SolverMove>(*m_best);
			}
			//if self.to_save_endgames and not is_egtb_loaded:
			//	best_move.set_data(best_move.score, best_move.depth(), val_dtz)
			//	self.positions.save_endgame(board, best_move, zbytes)
			update_max_move(best_move->score());
			num_evaluated_endgames++;
			if (!to_copy_solution && best_move->score() < MATE_VALUE - 267)
				emit_message(QString(".....EGTB score %1: %2").arg(best_move->scoreText()).arg(get_move_stack(board)), MessageType::warning);
		}
		else if (best_move = get_proven_move(move); best_move)
		{
			num_proven_moves++;
		}
		else
		{
			shared_ptr<SolutionEntry> engine_entry;
			evaluate_position(move, info, best_move, solver_move, engine_entry);
			auto reply_san = [&](const QString& reply_lan) {
				QString san = reply_lan;
				board->makeMove(best_move->move(board));
				auto reply = board->moveFromLanString(reply_lan);
				if (!reply.isNull())
					san = board->moveString(reply, Chess::Board::StandardAlgebraic);
				board->undoMove();
				return san;
			};
			// Proves the engine's move. The searches of a proof can miss a mate, so a failed proof is
			// retried with larger limits (the hash is kept). Returns the reply the retry has failed against.
			auto prove_engine_move = [&]() {
				QString failed_reply = prove(*engine_entry);
				if (failed_reply.isEmpty())
					return failed_reply;
				QString first_reply = failed_reply;
				failed_reply = prove(*engine_entry, PROOF_RETRY_EFFORT);
				if (failed_reply.isEmpty())
					emit_message(QString("...Proof retried: %1 %2 proven with %3x after %4 at first: %5")
					                 .arg(best_move->san(board))
					                 .arg(best_move->scoreText())
					                 .arg(PROOF_RETRY_EFFORT)
					                 .arg(reply_san(first_reply))
					                 .arg(get_move_stack(board)),
					             MessageType::std);
				return failed_reply;
			};
			auto report_failed_proof = [&](const QString& failed_reply, bool is_again) {
				emit_message(QString("...Proof failed%1: %2 %3, no mate in time after %4 with %5x: %6")
				                 .arg(is_again ? " again" : "")
				                 .arg(best_move->san(board))
				                 .arg(best_move->scoreText())
				                 .arg(reply_san(failed_reply))
				                 .arg(PROOF_RETRY_EFFORT)
				                 .arg(get_move_stack(board)),
				             is_again ? MessageType::warning : MessageType::bold);
			};
			if (is_proof_needed(engine_entry, best_move)) {
				QString failed_reply = prove_engine_move();
				if (!failed_reply.isEmpty()) {
					// The engine's mate is probably wrong (e.g. it came from the engine's hash): the
					// position is searched again with an empty hash, and its saved move is ignored.
					report_failed_proof(failed_reply, false);
					refuted_key = board->key();
					to_clear_engine_hash = true;
					engine_entry.reset();
					evaluate_position(move, info, best_move, solver_move, engine_entry);
					refuted_key = 0;
					to_clear_engine_hash = false;
					if (is_proof_needed(engine_entry, best_move)) {
						failed_reply = prove_engine_move();
						if (!failed_reply.isEmpty())
							report_failed_proof(failed_reply, true); // kept: the subtree shows the real mate
						else
							emit_message(QString("...Searched again: %1 %2, proven: %3")
							                 .arg(best_move->san(board))
							                 .arg(best_move->scoreText())
							                 .arg(get_move_stack(board)),
							             MessageType::std);
					}
					else {
						emit_message(QString("...Searched again: %1 %2, no proof (not the engine's move or no mate): %3")
						                 .arg(best_move->san(board))
						                 .arg(best_move->scoreText())
						                 .arg(get_move_stack(board)),
						             MessageType::std);
					}
				}
			}
		}
		is_solver_path = (solver_move && solver_move->pgMove == best_move->pgMove) || (is_solver_Watkins && (board->plyCount() < sol->WatkinsStartingPly));
		if (!info.is_alt())
		{
			if (best_move->score() > ABOVE_EG) {
				if (info.num_winning_moves < numeric_limits<uint8_t>::max())
					info.num_winning_moves++;
				else
					emit_message(QString("Winning depth overflow %1").arg(get_move_stack(board)), MessageType::warning);
			}
			bool is_stop = is_stop_move(*best_move, info);
			add_existing(*best_move, is_stop);
		}
	}
	if (move.score() != UNKNOWN_SCORE
		&& move.score() > ABOVE_EG
		&& move.score() > best_move->score() - 1
		&& (move.score() < FORCED_MOVE || move.score() > WIN_THRESHOLD)
		&& (best_move->score() < FORCED_MOVE || best_move->score() > WIN_THRESHOLD)
		&& best_move != solver_move)
	{
		auto move_stack = get_move_stack(board);
		QString num_not_best = (best_move->score() > ABOVE_EG) ? QString::number(move.score() - (best_move->score() - 1)) : "!!";
		emit_message(QString("...WORSE EVAL %1! %2-->%3: %4 in %5")
		                .arg(num_not_best)
		                .arg(move.scoreText())
		                .arg(SolutionEntry::score2Text(best_move->score() - 1))
		                .arg(best_move->san(board))
		                .arg(move_stack),
			MessageType::bold);
	}
	if ((is_endgame && !evaluate_endgames
			&& (num_pieces <= ::variant::TB_PIECES || (num_pieces == ::variant::TB_PIECES + 1 && !to_copy_solution && best_move->score() > endgame5_score_limit)))
		|| (info.is_alt() && info.alt_steps >= max_alt_steps))
		move.set_score((is_endgame && to_copy_solution && best_move->score() == DRAW_EG) ? DRAW_EG : best_move->score() - 1);
	else
		move.moves.push_back(best_move);
}

void Solver::evaluate_position(SolverMove& move, SolverState& info, pMove& best_move, pMove& solver_move, std::shared_ptr<SolutionEntry>& engine_entry)
{
	auto only_move = get_only_move(move, info);
	if (to_copy_solution) {
		if (!only_move && !solver_move && !to_allow_override_when_copying) {
			QString msg = QString("In the Watkins solution used, no continuation is found for the next position: %1").arg(get_move_stack(board));
			throw runtime_error(msg.toStdString());
		}
		if (to_allow_override_when_copying) {
			best_move = get_alt_move();
			if (best_move)
				return;
		}
		best_move = only_move ? only_move : solver_move;
		if (best_move || !to_allow_override_when_copying)
			return;
	}
	
	if (only_move)
		best_move = only_move;
	else {
		// atomic: many moves have high scores, so a wide multi-PV search mostly wastes time
		bool is_super_boost = !::variant::is_atomic && solver_move && (is_solver_path || !is_solver_Watkins);
		engine_result.reset();
		best_move = get_engine_move(move, info, is_super_boost);
		engine_entry = engine_result; // before the alternatives are evaluated (they use engine_result too)
		engine_result.reset();
	}
	if (best_move->score() >= solver_stop_score
		|| (info.is_alt() && info.alt_steps >= max_alt_steps)
		|| (!info.is_alt() && best_move->is_overridden()))
		return;

	if (force_cached_transpositions)
	{
		auto cached_move = find_cached_move();
		if (cached_move && cached_move->pgMove != best_move->pgMove && cached_move->score() >= best_move->score() && cached_move->score() > FORCED_MOVE
			&& best_move->score() != FORCED_MOVE && best_move->depth_time() != MANUAL_VALUE && !board->isRepetition(cached_move->move(board)))
		{
			if (QSettings().value("solutions/log_transpositions", true).toBool())
			{
				QString msg;
				if (best_move->score() == cached_move->score()) {
					msg = QString("..Transp %1->%2 %3: %4")
						.arg(best_move->san(board))
						.arg(cached_move->san(board))
						.arg(best_move->scoreText())
						.arg(get_move_stack(board));
				}
				else {
					msg = QString("..Transp %1->%2: %3->%4 %5")
						.arg(best_move->san(board))
						.arg(cached_move->san(board))
						.arg(best_move->scoreText())
						.arg(cached_move->scoreText())
						.arg(get_move_stack(board));
				}
				emit_message(msg, MessageType::std);
			}
			best_move = cached_move;
		}
	}

	if (!solver_move || solver_move->pgMove == best_move->pgMove)
		return;

	if (best_move->score() < solver_score)
	{
		best_move = solver_move;
		if (!info.is_alt())
			num_moves_from_solver++;
		return;
	}

	if (max_alt_steps < 0 || info.is_alt())
		return;

	bool is_already_in_cache = false;
	auto alt_move = get_alt_move();
	if (alt_move)
	{
		if (alt_move->pgMove == best_move->pgMove)
			is_already_in_cache = true;
		else if (alt_move->pgMove == solver_move->pgMove)
		{
			best_move = solver_move;
			num_moves_from_solver++;
			is_already_in_cache = true;
		}
	}
	if (is_already_in_cache)
		return;

	auto alt_solver_move = make_shared<SolverMove>(*solver_move);
	board->makeMove(alt_solver_move->move(board));
	vector<pMove> alt_solver_tree({ alt_solver_move });
	SolverState alt_solver_info(true, 0, best_move->score());
	process_move(alt_solver_tree, alt_solver_info);
	board->undoMove();
	is_solver_path = false;
	if (best_move->score() < alt_solver_move->score() || best_move->score() <= ABOVE_EG)
	{
		auto alt_engine_move = make_shared<SolverMove>(*best_move);
		board->makeMove(alt_engine_move->move(board));
		vector<pMove> alt_engine_tree({ alt_engine_move });
		SolverState alt_engine_info(false, 0, alt_solver_move->score());
		process_move(alt_engine_tree, alt_engine_info);
		board->undoMove();
		if (alt_solver_move->score() > alt_engine_move->score()
		    || (alt_engine_move->score() < ABOVE_EG && alt_solver_move->score() + min_diff_to_select_engine_move > alt_engine_move->score()))
		{
			emit_message(QString("..SolutionMove %1->%2: %3->%4: %5")
								.arg(alt_engine_move->san(board))
								.arg(alt_solver_move->san(board))
								.arg(alt_engine_move->scoreText())
								.arg(alt_solver_move->scoreText())
								.arg(get_move_stack(board, false, 400)));
			//solver_move->set_score(alt_solver_move->score());
			best_move = solver_move; // alt_solver_move
			num_moves_from_solver++;
		}
	}
	assert(!best_move->is_overridden());
	if (best_move->is_overridden())
		emit_message(QString("Overridden move has been replaced with %1: %2")
		            .arg(best_move->san(board))
		            .arg(get_move_stack(board)),
			MessageType::warning);
	else
		save_alt(best_move);
}

Solver::pMove Solver::get_only_move(SolverMove& move, SolverState& info)
{
	if (!to_copy_only_moves || (info.alt_steps != NO_ALT_STEPS && info.alt_steps >= max_alt_steps))
		return nullptr;

	qint16 score = move.isNull() ? MANUAL_VALUE : move.score() > ABOVE_EG ? move.score() + 1 : move.score();
	quint32 depth = 1;
	pMove only_move = nullptr;
	auto legal_moves = board->legalMoves();
	if (legal_moves.size() != 1)
		return nullptr;

	quint32 depth_time = move.isNull() ? 0 : move.depth_time();
	only_move = make_shared<SolverMove>(legal_moves.front(), board, score, depth_time);
	only_move->set_depth(depth);
	bool to_save_only_moves = this->to_save_only_moves && !move.isNull() && move.score() != UNKNOWN_SCORE;
	save_data(only_move, to_save_only_moves);
	return only_move;
}

Solver::pMove Solver::get_engine_move(SolverMove& move, SolverState& info, bool is_super_boost, bool to_force_search)
{
	assert(!to_copy_solution || to_allow_override_when_copying);
	constexpr static qint16 REAL_MATE = MATE_VALUE - 90;

	/// Check cache.
	auto best_move = get_saved();
	if (best_move && best_move->is_overridden())
		return best_move;
	if (best_move && board->key() == refuted_key)
		best_move = nullptr; // its mate failed the proof (see find_solution()): searched again from scratch

	float max_search_time = 0.50f * s.max_search_time;
	quint32 old_best_move_depth = best_move ? best_move->depth() : 0;
	// An entry of the upper level at the lower level (no entry of the lower level yet): the upper level
	// is solved with other limits, so its time and depth don't exempt it from re-ensuring. The result is
	// saved at the lower level, so it's re-ensured only once.
	bool is_upper_entry = best_move && !only_upper_level && old_best_move_depth != MANUAL_VALUE
		&& new_positions.find(board->key()) == new_positions.end()
		&& !sol->bookEntry(board, FileType_positions_lower);
	bool is_score_ok = !s.to_reensure_winning_sequence
		|| move.isNull()
		|| move.score() == UNKNOWN_SCORE
		|| !best_move
	    || abs(move.score()) <= REAL_MATE
		|| abs(best_move->score()) > abs(move.score())
		|| (!is_upper_entry && best_move->time() > max_search_time)
	    || (!is_upper_entry && old_best_move_depth >= s.max_depth);
	bool re_ensure = (!is_score_ok && best_move) || (to_force_search && best_move);
	if (re_ensure && !to_force_search)
		emit_message(QString("...Re-ensure winning %1: %2->%3, %4 < %5: %6")
		                 .arg(best_move->san(board))
		                 .arg(move.scoreText())
		                 .arg(best_move->scoreText())
		                 .arg(best_move->time())
		                 .arg(max_search_time)
		                 .arg(get_move_stack(board)),
		             MessageType::std); // only a failure is in bold (see below)
	else if (is_score_ok && best_move && to_fix_engine_v0 && only_upper_level && best_move->is_old_version()) {
		bool is_last_move = is_stop_move(*best_move, info);
		is_score_ok = !is_last_move;
	}
	if (best_move && is_score_ok && !to_force_search) {
		assert(best_move->score() != ESOLUTION_VALUE || best_move->depth() != ESOLUTION_VALUE); // a esolution move might have been saved in a previous version of the app => skip it
		return best_move;
	}
	pMove old_best_move = best_move;

	/// Run engine.
	if (!re_ensure)
		num_new_moves++;
	solver_session->is_endgame = false;
	solver_session->is_super_boost = is_super_boost;
	solver_session->move_score = (move.isNull() || move.score() == UNKNOWN_SCORE) ? MoveEvaluation::NULL_SCORE : move.score();
	solver_session->alt_step = info.alt_steps; // (info.alt_steps == NO_ALT_STEPS) ? NO_ALT_STEPS : (max_alt_steps - info.alt_steps + 1);
	solver_session->to_clear_hash = to_clear_engine_hash;
	to_clear_engine_hash = false; // only for this search
//	best_move = Move(None);
	int depth = min_depth;
	int move_depth = move.isNull() ? 0 : static_cast<int>(move.depth());
	if (move_depth > 0 && min_depth < move_depth && move_depth <= s.max_depth)
		depth = (move_depth <= s.max_depth * 0.6f) ? (move_depth - 1) : min(move_depth - 3, static_cast<int>(s.max_depth * 0.6f));
	
	/// Set multiPV boost.
	solver_session->is_multi_boost = (depth >= s.multiPV_boost_depth 
	                                  && (move.isNull() || move.time() > s.multiPV_threshold_time)
	                                  && (move.score() == UNKNOWN_SCORE || abs(move.score()) < s.multiPV_stop_score));

	/// Ealuate.
	eval_result.clear();
	auto sleep_time = 0ms;
	status = Status::waitingEval;
	emit evaluatePosition();
	if (!board->MoveHistory().empty())
		emit newDataEvaluated(board->MoveHistory().back().key); // highlight the move being solved now, not after the evaluation
	while (true) {
		t_gui_update = steady_clock::now();
		qApp->processEvents();
		if (!eval_result.empty())
			break;
		if (status != Status::waitingEval)
			throw stopProcessing();
		if (sleep_time < MAX_SLEEP_TIME)
			sleep_time += 5ms;
		this_thread::sleep_for(sleep_time);
	}
	status = Status::solving;

	/// Process results.
	if (eval_result.empty())
		throw stopProcessing();
	best_move = make_shared<SolverMove>(eval_result.data);
	engine_result = make_shared<SolutionEntry>(*eval_result.data);
	last_engine_key = board->key();

	/// Update cache.
	bool is_score_better = !old_best_move || (best_move->score() > ABOVE_EG && best_move->score() > old_best_move->score());
	bool is_more_time = false;
	if (old_best_move)
	{
		quint32 time = best_move->time();
		if (eval_result.is_only_move)
			best_move->set_time(max(max(999U, static_cast<quint32>(max_search_time) + 1), time));
		if (!is_score_better
			&& old_best_move_depth != ESOLUTION_VALUE
		//	&& old_best_move_depth > depth
		//	&& old_best_move->time() <= max_search_time
		//	&& best_move->time() > max_search_time)
			&& !old_best_move->is_old_version())
		{
			best_move->pgMove = old_best_move->pgMove;
			best_move->set_score(old_best_move->score());
			quint32 old_time = old_best_move->time();
			best_move->set_depth_time(old_best_move->depth_time());
			if (time > old_time) {
				is_more_time = true;
				best_move->set_time(time);
			}
		}
		else
		{
			best_move->set_time(max(best_move->time(), old_best_move->time()));
		}
	}

	if (eval_result.is_only_move)
	{
		qint16 score = (move.score() && move.score() > ABOVE_EG) ? (move.score() + 1) : move.score();
		if (best_move->score() < score)
			best_move->set_score(score);
	}

	// The engine has failed to restore the expected mate (dont_lose_winning_sequence): mark the move
	// as searched long enough. Otherwise it is searched again in every run: its time is the time of
	// its best line, which is usually not above max_search_time (the node limit by default).
	bool is_restore_failed = s.dont_lose_winning_sequence && !eval_result.is_only_move
		&& !move.isNull() && move.score() != UNKNOWN_SCORE && abs(move.score()) > REAL_MATE
		&& abs(best_move->score()) <= abs(move.score()) && best_move->time() <= max_search_time;
	if (is_restore_failed) {
		emit_message(QString("...Restore failed %1: %2->%3, t=%4 marked as %5: %6")
		                 .arg(best_move->san(board))
		                 .arg(move.scoreText())
		                 .arg(best_move->scoreText())
		                 .arg(best_move->time())
		                 .arg(static_cast<quint32>(max_search_time) + 1)
		                 .arg(get_move_stack(board)),
		             MessageType::bold);
		best_move->set_time(static_cast<quint32>(max_search_time) + 1);
		auto [it_failed, is_new] = failed_restores.try_emplace(board->key(), move.score());
		if (!is_new && it_failed->second < move.score())
			it_failed->second = move.score();
	}
	else if (re_ensure && !to_force_search && abs(best_move->score()) <= abs(move.score())) {
		emit_message(QString("...Re-ensure failed %1: %2->%3, t=%4: %5")
		                 .arg(best_move->san(board))
		                 .arg(move.scoreText())
		                 .arg(best_move->scoreText())
		                 .arg(best_move->time())
		                 .arg(get_move_stack(board)),
		             MessageType::bold);
	}

	if (!old_best_move
		|| depth >= old_best_move_depth
		|| is_more_time
		|| is_restore_failed
		|| is_upper_entry // the lower level gets its own entry (see above)
		|| eval_result.is_only_move
		|| old_best_move_depth == ESOLUTION_VALUE
		|| is_score_better
		|| old_best_move->is_old_version())
	{
		save_data(best_move, !best_move->is_overridden());
		//if (multi_mode == 1) save_multi(board, best_move, zbytes);
	}

	eval_result.clear();
	return best_move;
}

Solver::pMove Solver::get_proven_move(const SolverMove& move) const
{
	if (only_upper_level || to_copy_solution)
		return nullptr;
	auto entry = sol->bookEntry(board, FileType_positions_engine);
	if (!entry)
		return nullptr;
	// A proof finds a mate within its budget, not the shortest one. If a shorter mate is
	// expected here, the engine searches for it (e.g. a proof of a longer mate found a
	// longer line in this position).
	if (move.score() != UNKNOWN_SCORE && move.score() > WIN_THRESHOLD && entry->score() - 1 < move.score())
		return nullptr;
	auto alt_move = get_alt_move();
	if (alt_move && alt_move->is_overridden())
		return nullptr;
	// A saved move with a shorter mate (e.g. saved manually or found by a search of this position):
	// the engine path takes it without a search (it meets the expected mate as the proof does)
	auto saved_move = get_saved();
	if (saved_move && saved_move->score() > entry->score())
		return nullptr;
	auto proven_move = entry->move(board);
	if (proven_move.isNull() || !board->isLegalMove(proven_move) || board->isRepetition(proven_move))
		return nullptr;
	return make_shared<SolverMove>(entry);
}

bool Solver::is_research_needed(const SolverMove& move, const SolverState& info) const
{
	if (!to_research_after_subtree || info.is_alt())
		return false;
	// Once per position and run, unless a shorter mate is expected now (transpositions)
	auto it_researched = researched_positions.find(board->key());
	if (it_researched != researched_positions.end() && it_researched->second >= move.score())
		return false;
	size_t num_pieces = board->numPieces();
	if (num_pieces <= ::variant::TB_PIECES)
		return false;
	if (num_pieces == ::variant::TB_PIECES + 1) {
		auto [position, state] = boardToPosition(board);
		if (is_endgame_available(position))
			return false;
	}
	return true;
}

void Solver::research_transposition(SolverMove& move, const SolverMove& solved_move, SolverState& info, int num_forced_moves)
{
	auto legal_moves = board->legalMoves();
	if (legal_moves.size() != 1) {
		research_after_subtree(move, solved_move, info, num_forced_moves ? "after forced moves" : "transp");
		return;
	}
	// The only move can't be improved, but its replies may lead to positions solved earlier in this
	// run with longer mates: they are re-searched instead (otherwise the line stays longer in every run).
	constexpr static int MAX_FORCED_MOVES = 3;
	if (num_forced_moves >= MAX_FORCED_MOVES
	    || solved_move.is_overridden()
	    || move.score() <= WIN_THRESHOLD
	    || move.score() >= MATE_VALUE - 2
	    || !is_research_needed(move, info))
		return;
	researched_positions[board->key()] = move.score();
	qint16 reply_score = move.score() + 1; // the score of the replies to the only move, as in process_move()
	board->makeMove(legal_moves.front());
	for (const auto& reply : board->legalMoves()) {
		SolverMove reply_node(reply, board, reply_score, move.depth_time());
		board->makeMove(reply);
		auto existing = get_existing(board);
		if (existing && existing->score() - 1 < reply_score) // see is_worst_trans in analyse_position()
			research_transposition(reply_node, *existing, info, num_forced_moves + 1);
		board->undoMove();
	}
	board->undoMove();
}

void Solver::research_after_subtree(SolverMove& move, const SolverMove& solved_move, SolverState& info, const char* reason)
{
	// The solved move gives a longer mate than expected. The engine searches the position again:
	// now its hash has the lines of the subtree, so it may find a shorter mate it missed before.
	// A shorter mate is saved for the next run (this run keeps the solved subtree).
	if (solved_move.is_overridden() || !is_research_needed(move, info))
		return;
	if (board->legalMoves().size() <= 1)
		return;
	auto alt_move = get_alt_move();
	if (alt_move && alt_move->is_overridden())
		return;

	auto saved_move = get_saved();
	qint16 score_to_beat = solved_move.score();
	if (saved_move && saved_move->score() > score_to_beat)
		score_to_beat = saved_move->score();
	researched_positions[board->key()] = move.score();
	emit_message(QString("...Re-search %1 %2 %3: %4")
	                 .arg(reason)
	                 .arg(solved_move.san(board))
	                 .arg(SolutionEntry::score2Text(solved_move.score()))
	                 .arg(get_move_stack(board)),
	             MessageType::std);
	engine_result.reset();
	get_engine_move(move, info, false, true); // saves a better move
	auto result = engine_result;
	engine_result.reset();
	if (result && result->score() > score_to_beat) {
		emit_message(QString("...Re-search found %1 %2 (used in the next run): %3")
		                 .arg(result->san(board))
		                 .arg(result->getScore(false))
		                 .arg(get_move_stack(board)),
		             MessageType::std);
	}
	else {
		QString best = result ? QString("%1 %2").arg(result->san(board)).arg(result->getScore(false)) : "nothing";
		emit_message(QString("...Re-search failed, found %1: %2")
		                 .arg(best)
		                 .arg(get_move_stack(board)),
		             MessageType::bold);
	}
}

bool Solver::is_proof_needed(const std::shared_ptr<SolutionEntry>& engine_entry, const pMove& best_move) const
{
	// The engine's cache (TT) is useful for the proof of the engine's move only.
	return engine_entry && best_move && engine_entry->pgMove == best_move->pgMove && !best_move->is_overridden()
	       && !only_upper_level && !to_copy_solution && engine_entry->score() > WIN_THRESHOLD;
}

QString Solver::prove(const SolutionEntry& move, int effort)
{
	int mate = MATE_VALUE - move.score();
	proof_request = make_shared<ProofRequest>(ProofRequest{ move.move(board), mate, effort });
	proof_result.reset();

	/// Prove.
	auto sleep_time = 0ms;
	status = Status::waitingProof;
	emit provePosition();
	while (true) {
		t_gui_update = steady_clock::now();
		qApp->processEvents();
		if (proof_result)
			break;
		if (status != Status::waitingProof)
			throw stopProcessing();
		if (sleep_time < MAX_SLEEP_TIME)
			sleep_time += 5ms;
		this_thread::sleep_for(sleep_time);
	}
	status = Status::solving;

	/// Process results.
	auto lines = proof_result;
	proof_result.reset();
	proof_request.reset();
	return save_proof(*lines, mate, proof_engine_version);
}

QString Solver::save_proof(const QStringList& lines, int mate, uint8_t engine_version)
{
	// Returns the first reply (UCI) that the proof has failed against: no mate in time was found after
	// it ("open fail"; not "open budget": then the nodes ran out).
	QString failed_reply;
	if (lines.isEmpty())
		return failed_reply; // not proven (e.g. the engine can't prove)

	num_proofs++;
	quint32 depth = min(static_cast<quint32>(2 * mate), REAL_DEPTH_LIMIT);
	quint32 learn = (static_cast<quint32>(s.proof_time) << 16) | (static_cast<quint32>(engine_version) << 8) | depth;
	shared_ptr<Chess::Board> pos(Chess::BoardFactory::create(::variant::NAME));
	vector<pair<quint64, SolutionEntry>> entries;
	size_t num_errors = 0;
	for (const auto& line : lines)
	{
		update_gui(); // a proof can have many positions
		if (status != Status::solving)
			break; // stopped: save what has been read (the walk falls back to the engine where a move is missing)
		auto tokens = line.split(' ', Qt::SkipEmptyParts);
		if (tokens.isEmpty())
			continue;
		if (tokens[0] == "proofreply") {
			num_proof_replies++;
			if (tokens.size() > 2 && tokens[2] == "ok")
				num_proven_replies++;
			else if (tokens.size() > 3 && tokens[2] == "open" && tokens[3] == "fail" && failed_reply.isEmpty())
				failed_reply = tokens[1];
			continue;
		}
		if (tokens[0] != "proof")
			continue;
		// proof <fen> <move> <plies>
		bool is_ok = (tokens.size() >= 4);
		int plies = is_ok ? tokens.back().toInt(&is_ok) : 0;
		Chess::Move move;
		if (is_ok && plies > 0 && pos->setFenString(tokens.mid(1, tokens.size() - 3).join(' ')))
			move = pos->moveFromLanString(tokens[tokens.size() - 2]);
		if (move.isNull() || pos->sideToMove() != our_color) {
			num_errors++;
			continue;
		}
		qint16 score = MATE_VALUE - (plies + 1) / 2;
		// Keep the shorter mate: then the mates get shorter along the stored moves, so they can't form a cycle.
		auto old_entry = sol->bookEntry(pos.get(), FileType_positions_engine);
		if (old_entry && old_entry->score() >= score)
			continue;
		SolutionEntry entry(OpeningBook::moveToBits(pos->genericMove(move)), reinterpret_cast<quint16&>(score), learn);
		entries.emplace_back(pos->key(), entry);
		if (positions.find(pos->key()) != positions.end())
			num_proof_positions_solved++; // saved anyway: a re-run of the lower level uses it
	}
	sol->addToBook(entries, FileType_positions_engine);
	num_proof_positions += entries.size();
	if (num_errors)
		emit_message(QString("Failed to read %1 proof lines: %2").arg(num_errors).arg(get_move_stack(board)), MessageType::warning);
	if (status != Status::solving)
		throw stopProcessing();
	return failed_reply;
}

void Solver::update_max_move(int16_t score, QString move_sequence)
{
	int16_t mate_in = MATE_VALUE - score;
	int16_t new_num_moves = board->plyCount() / 2 + mate_in;
	//if board.turn == chess.WHITE:
	//	new_num_moves -= 1
	if ((new_num_moves <= max_num_moves) && (!to_print_all_max || new_num_moves != max_num_moves))
		return;
	bool is_new_max = (new_num_moves > max_num_moves);
	if (is_new_max)
		set_max_num_moves(new_num_moves);
	if (mate_in <= WIN_THRESHOLD) {
		if (!to_log_max_line())
			return;
		auto move_stack = get_move_stack(board, false);
		if (!move_sequence.isEmpty())
			move_sequence = " " + move_sequence;
		if (is_new_max)
			onLogUpdate();
		emit_message(QString("MAX #%1: %2%3").arg(new_num_moves).arg(move_stack).arg(move_sequence),
			is_new_max ? MessageType::bold : MessageType::std, true);
	}
	else {
		auto move_stack = get_move_stack(board, false);
		if (!move_sequence.isEmpty())
			move_sequence = " " + move_sequence;
		emit_message(QString("..WRONG win_in=%1: %2 %3").arg(mate_in).arg(move_stack).arg(move_sequence), MessageType::warning);
	}
}

bool Solver::is_stop_move(const SolverMove& best_move, const SolverState& info) const
{
	if (best_move.is_overridden())
		return false;
	if (best_move.score() > score_hard_limit)
		return true;
	if (best_move.score() <= s.score_limit)
		return false;
	if (info.num_winning_moves < min_winning_sequence)
		return false;
	if (!check_depth_limit)
		return true;
	quint32 best_move_depth = best_move.depth();
	if (best_move_depth == 0)
		return false;
	if (best_move_depth <= get_max_depth(best_move.score(), board->numPieces()))
		return false;
	return (best_move_depth <= REAL_DEPTH_LIMIT);
}

Solver::pMove Solver::get_existing(pBoard board) const
{
	auto it = positions.find(board->key());
	if (it == positions.end())
		return nullptr;
	auto& bytes = it->second;
	return SolverMove::fromBytes(bytes);
}

Solver::pMove Solver::get_solution_move() const
{
	auto entries = sol->eSolutionEntries(board, !to_copy_solution);
	if (entries.empty())
		return nullptr;
	return make_shared<SolverMove>(entries.front());
}

Solver::pMove Solver::get_esolution_move() const
{
	auto esol1 = only_upper_level ? FileType_solution_upper : FileType_solution_lower;
	auto esol2 = only_upper_level ? FileType_solution_lower : FileType_solution_upper;
	auto entry = sol->bookEntry(board, esol1, !to_copy_solution);
	if (!entry) {
		entry = sol->bookEntry(board, esol2, !to_copy_solution);
		if (!entry)
			return nullptr;
	}
	return make_shared<SolverMove>(entry);
}

Solver::pMove Solver::get_alt_move() const
{
	auto alts1 = only_upper_level ? FileType_alts_upper : FileType_alts_lower;
	auto alts2 = only_upper_level ? FileType_alts_lower : FileType_alts_upper;
	auto entry = sol->bookEntry(board, alts1);
	if (!entry) {
		entry = sol->bookEntry(board, alts2);
		if (!entry)
			return nullptr;
	}
	return make_shared<SolverMove>(entry);
}

Solver::pMove Solver::get_saved() const
{
	auto it = new_positions.find(board->key());
	if (it != new_positions.end()) {
		auto& bytes = it->second;
		return SolverMove::fromBytes(bytes);
	}
	auto alts1 = only_upper_level ? FileType_alts_upper : FileType_alts_lower;
	auto alts2 = only_upper_level ? FileType_alts_lower : FileType_alts_upper;
	auto alt_entry = sol->bookEntry(board, alts1);
	if (!alt_entry)
		alt_entry = sol->bookEntry(board, alts2);

	auto pos1 = only_upper_level ? FileType_positions_upper : FileType_positions_lower;
	auto pos2 = only_upper_level ? FileType_positions_lower : FileType_positions_upper;
	auto pos_entry = sol->bookEntry(board, pos1);
	if (!pos_entry)
		pos_entry = sol->bookEntry(board, pos2);
	
	if (alt_entry && alt_entry->is_overridden()) {
		if (pos_entry && alt_entry->score() < pos_entry->score())
			alt_entry->weight = pos_entry->weight;
		return make_shared<SolverMove>(alt_entry);
	}

	if (!pos_entry)
		return nullptr;
	return make_shared<SolverMove>(pos_entry);
}

Solver::pMove Solver::find_cached_move() const
{
	Chess::Move best_move;
	qint16 best_score = UNKNOWN_SCORE;
	quint32 best_depthtime = 0;
	shared_ptr<Chess::Board> temp_board(board->copy());
	auto legal_moves = temp_board->legalMoves();
	for (auto& move : legal_moves)
	{
		Chess::Move move_i;
		qint16 score_i = UNKNOWN_SCORE;
		quint32 depthtime_i = 0;
		temp_board->makeMove(move);
		for (auto& opp_move : temp_board->legalMoves())
		{
			temp_board->makeMove(opp_move);
			auto cached_move = get_existing(temp_board);
			temp_board->undoMove();
			if (!cached_move)
			{
				score_i = UNKNOWN_SCORE;
				move_i = Chess::Move();
				depthtime_i = 0;
				break;
			}
			if (score_i == UNKNOWN_SCORE || cached_move->score() < score_i)
			{
				score_i = cached_move->score();
				move_i = move;
				depthtime_i = cached_move->depth_time();
			}
		}
		temp_board->undoMove();
		if (score_i != UNKNOWN_SCORE)
		{
			qint16 score_i_1 = score_i >= MATE_THRESHOLD ? (score_i - 1) : score_i;
			if (best_score == UNKNOWN_SCORE || score_i_1 > best_score)
			{
				best_move = move_i;
				best_score = score_i_1;
				best_depthtime = depthtime_i;
			}
		}
	}
	// best_depthtime is for the best opp move only, it shouldn't be used
	if (best_move.isNull())
		return nullptr;
	return make_shared<SolverMove>(best_move, board, best_score, best_depthtime);
}

void Solver::add_existing(const SolverMove& move, bool is_stop_move)
{
	int16_t new_num_moves = static_cast<int16_t>(board->plyCount() / 2);
	if (move.isNull()) {
		//if board.turn == chess.WHITE:
		//	new_num_moves -= 1
		if (new_num_moves > max_num_moves) {
			set_max_num_moves(new_num_moves);
			if (to_log_max_line()) {
				onLogUpdate();
				auto move_stack = get_move_stack(board, false);
				emit_message(QString("MAX #%1: %2").arg(max_num_moves).arg(move_stack), MessageType::bold, true);
			}
		}
		return;
	}
	if (is_stop_move) {
		int16_t mate_in = MATE_VALUE - move.score();
		new_num_moves += mate_in;
	}
	if (!to_update_max_only_when_finish) {
		if (new_num_moves > max_num_moves) {
			set_max_num_moves(new_num_moves);
			if (is_stop_move && to_log_max_line()) {
				onLogUpdate();
				auto move_stack = get_move_stack(board, false);
				emit_message(QString("MAX #%1: %2").arg(max_num_moves).arg(move_stack), MessageType::bold, true);
			}
		}
		else if (to_print_all_max && new_num_moves == max_num_moves && is_stop_move && to_log_max_line()) {
			onLogUpdate();
			auto move_stack = get_move_stack(board, false);
			emit_message(QString("nMAX #%1: %2").arg(new_num_moves).arg(move_stack));
		}
	}
	positions[board->key()] = move.toBytes();
}

void Solver::set_max_num_moves(int16_t num_moves)
{
	max_num_moves = num_moves;
	num_max_lines = 0; // a longer mate: its lines are counted again
}

bool Solver::to_log_max_line()
{
	if (max_lines_per_mate < ALL_MAX_LINES_PER_MATE && num_max_lines >= max_lines_per_mate)
		return false;
	num_max_lines++;
	return true;
}

void Solver::save_data(pcMove move, bool to_save)
{
	new_positions[board->key()] = move->toBytes();
	if (to_save)
		sol->addToBook(board, move->toBytes(), only_upper_level ? FileType_positions_upper : FileType_positions_lower);
}

void Solver::save_alt(pcMove move)
{
	sol->addToBook(board, move->toBytes(), only_upper_level ? FileType_alts_upper : FileType_positions_lower);
}

Chess::Side Solver::sideToWin() const
{
	return our_color;
}

std::shared_ptr<SolverSession> Solver::whatToSolve() const
{
	if (status != Status::waitingEval)
		return nullptr;
	return solver_session;
}

std::shared_ptr<ProofRequest> Solver::whatToProve() const
{
	if (status != Status::waitingProof)
		return nullptr;
	return proof_request;
}

std::shared_ptr<Chess::Board> Solver::positionToSolve() const
{
	return board;
}

bool Solver::isSolving() const
{
	return (status == Status::solving) || (status == Status::waitingEval) || (status == Status::waitingProof);
}

bool Solver::isBusy() const
{
	return status != Status::idle;
}

bool Solver::create_book(pMove tree_front, int num_opening_moves)
{
	bool is_ok = true;
	positions.clear();
	prepared_transpositions.clear();
	all_entries.clear();
	num_processed = 0;
	auto [num_nodes, score, saved_positions, transpositions] = prepare_moves(tree_front);
	bool is_their_turn = (board->sideToMove() != our_color);
	qint16 tree_score = UNKNOWN_SCORE;
	correct_score(tree_score, score, is_their_turn, tree_front);
	emit Message(QString("Number of nodes: %L1").arg(num_nodes));
	qint16 mate_score = MATE_VALUE - tree_front->score();
	bool is_mate_fake = (MATE_VALUE - FAKE_MATE_VALUE < mate_score && mate_score <= MATE_VALUE - FAKE_DRAW_SCORE);
	if (is_mate_fake)
		mate_score -= MATE_VALUE - FAKE_MATE_VALUE;
	emit Message(QString("Mate score%1: %2 = %3 + %4")
	                 .arg(is_mate_fake ? " (FAKE)" : "")
	                 .arg(num_opening_moves + mate_score)
	                 .arg(num_opening_moves)
	                 .arg(mate_score));
	
	auto path_book = sol->path(only_upper_level ? FileType_book_upper : FileType_book);
	auto path_bak = Solution::ext_to_bak(path_book);
	save_book(path_bak);
	QFileInfo fi(path_book);
	if (fi.exists())
	{
		sol->releaseBook(sol->book_main);
		bool is_removed = QFile::remove(path_book);
		if (!is_removed) {
			emit Message(QString("Failed to delete the existing book:\n\n%1").arg(path_book), MessageType::error);
			is_ok = false;
		}
	}
	bool is_renamed = QFile::rename(path_bak, path_book);
	if (!is_renamed) {
		emit Message(QString("Failed to save the book:\n\nTemporary file path: %1\nBook file path: %2").arg(path_bak).arg(path_book), MessageType::error);
		is_ok = false;
	}
	if (transpositions.size()) {
		emit Message(QString("Number of unused transpositions: %1").arg(transpositions.size()), MessageType::warning);
		is_ok = false;
	}
	if (saved_positions.size() != prepared_transpositions.size()) {
		emit Message(QString("Number of saved transpositions %1 is different from the number of prepared transpositions %2")
		                 .arg(saved_positions.size())
		                 .arg(prepared_transpositions.size()),
		             MessageType::warning);
		is_ok = false;
	}
	//assert(saved_positions.size() == trans.size());
	prepared_transpositions.clear();
	all_entries.clear();

	if (is_ok)
	{
		fi.refresh();
		QSettings s(sol->path(FileType_spec), QSettings::IniFormat);
		s.beginGroup("info");
		QString state_param = only_upper_level ? "state_upper_level" : "state_lower_level";
		bool is_full = is_renamed && skip_branches.empty() && fi.exists();
		int state_value = is_full ? (int)SolutionInfoState::all_branches : (int)SolutionInfoState::unknown;
		if (num_warnings == 0 && num_suboptimal_warnings == 0) // the hidden warnings: the lines aren't the shortest yet
			state_value |= (int)SolutionInfoState::improved;
		s.setValue(state_param, state_value);
		QString timestamp_param = only_upper_level ? "timestamp_upper_level" : "timestamp_lower_level";
		int timestamp = is_full ? static_cast<int>(fi.lastModified().toSecsSinceEpoch()) : 0;
		s.setValue(timestamp_param, timestamp);
		s.endGroup();
	}

	sol->updateInfo();
	sol->loadBook();
	emit updateCurrentSolution();
	return is_ok;
}

void Solver::save_book(const QString& book_path)
{
	sort(all_entries.begin(), all_entries.end(),
		[](EntryRow& a, EntryRow& b)
		{
			for (size_t i = 0; i < 8; i++) {
			    if (reinterpret_cast<uint8_t&>(a[i]) < reinterpret_cast<uint8_t&>(b[i]))
				    return true;
			    if (reinterpret_cast<uint8_t&>(a[i]) > reinterpret_cast<uint8_t&>(b[i]))
				    return false;
			}
			for (size_t i = 10; i < 12; i++) {
			    if (reinterpret_cast<uint8_t&>(a[i]) < reinterpret_cast<uint8_t&>(b[i]))
					return false;
			    if (reinterpret_cast<uint8_t&>(a[i]) > reinterpret_cast<uint8_t&>(b[i]))
					return true;
			}
			return true;
		}
	);

	ofstream book(book_path.toStdString(), ios::binary | ios::out | ios::trunc);
	for (auto& entry : all_entries)
		book.write(entry.data(), entry.size());
	book.close();
}

void update(MapT& elements, const MapT& new_elements)
{
	for (const auto& elem : new_elements)
		elements[elem.first] = elem.second;
}

std::tuple<quint32, qint16, MapT, MapT> Solver::prepare_moves(pMove& move)
{
	// trans           - transpositions from the processing procedure
	// positions       - all positions from the processing procedure
	// prepared_transpositions - to accumulate all the transpositions in this function
	// saved_positions - positions saved in this branch because they will be used as transpositions in the next branches
	// transpositions  - transpositions used in this branch

	MapT saved_positions;
	MapT transpositions;
	bool is_their_turn = (board->sideToMove() != our_color);
	assert(is_their_turn || move->moves.size() <= 1);
	quint32 num_new_nodes = 0;
	qint16 score = UNKNOWN_SCORE;
	uint64_t key = board->key();
	if (move->moves.empty())
	{
		if (!is_their_turn)
		{
			auto it = prepared_transpositions.find(key);
			if (it != prepared_transpositions.end()) {
				auto& t = it->second;
				if (transpositions.find(key) == transpositions.end())
					transpositions[key] = t;
				score = t->score;
			}
			auto it_skip = skip_branches.find(board->key());
			if (it_skip != skip_branches.end()) {
				auto row = entry_to_bytes(board->key(), 0, it_skip->second, 0);
				all_entries.push_back(row);
			}
		}
	}
	else
	{
		for (auto& m : move->moves)
		{
			board->makeMove(m->move(board));
			auto [sub_num_nodes, sub_score, new_saved_positions, new_transpositions] = prepare_moves(m);
			num_new_nodes += sub_num_nodes;
			correct_score(score, sub_score, is_their_turn, m);
			if (!is_their_turn)
				expand_positions(new_saved_positions, new_transpositions);
			board->undoMove();
			update(saved_positions, new_saved_positions);
			update(transpositions, new_transpositions);
			if (is_their_turn)
				continue;
			// ONLY if not is_their_turn:
			assert(move->moves.size() == 1);
			num_new_nodes++;
			quint32 num_nodes = num_new_nodes;
			for (auto& d : transpositions)
				num_nodes += d.second->num_nodes;
			if (trans.find(key) != trans.end())
			{
				assert(saved_positions.find(key) == saved_positions.end() && prepared_transpositions.find(key) == prepared_transpositions.end());
				auto new_t = make_shared<Transposition>(num_new_nodes, new_saved_positions, new_transpositions, m->score());
				prepared_transpositions[key] = new_t;
				saved_positions[key] = new_t;
			}
			auto row = entry_to_bytes(board->key(), m->pgMove, m->score(), num_nodes);
			all_entries.push_back(row);
			num_processed++;
			if (num_processed % 5000 == 0)
				emit_message(QString("Prepared %1").arg(num_processed));
		}
	}
	return { num_new_nodes, score, saved_positions, transpositions };
}

void Solver::correct_score(qint16& score, qint16 sub_score, bool is_their_turn, pMove& m)
{
	qint16 new_score;
	if (sub_score == UNKNOWN_SCORE)
	{
		new_score = m->score();
	}
	else
	{
		new_score = is_their_turn ? (sub_score - 1) : sub_score;
		//assert(m->score <= new_score);
		if (m->score() > new_score) {
			emit_message(QString("...Wrong transp score %1: %2 > %3! in %4")
				                .arg(m->score() - new_score)
				                .arg(m->scoreText())
				                .arg(SolutionEntry::score2Text(new_score))
				                .arg(get_move_stack(board)),
			             MessageType::bold);
		}
		//else if (m->score() < new_score) {
		//	//emit_message(QString("Correct score from %1 to %2 for %3").arg(m->scoreText()).arg(SolutionEntry::score2Text(new_score)).arg(get_move_stack(board)));
		//}
		m->set_score(new_score);
	}

	if (score == UNKNOWN_SCORE || new_score < score)
		score = new_score;
}

void Solver::expand_positions(MapT& saved_positions, MapT& transpositions)
{
	/// Merge all saved positions (depth=1)
	MapT to_add;
	for (auto& d : saved_positions)
		update(to_add, d.second->sub_saved_positions);
	update(saved_positions, to_add);
	for (auto& d : transpositions)
		update(saved_positions, d.second->sub_saved_positions);

	/// Merge all transpositions (depth=1)
	to_add.clear();
	for (auto& d : transpositions)
		for (auto& [sub_key, sub_t] : d.second->sub_trans_positions)
			if (saved_positions.find(sub_key) == saved_positions.end())
				to_add[sub_key] = sub_t;
	update(transpositions, to_add);

	/// Clear transpositions (after all sub-items have been expanded)
	for (auto it = transpositions.begin(); it != transpositions.end();)
	{
		if (saved_positions.find(it->first) == saved_positions.end())
			++it;
		else
			it = transpositions.erase(it);
	}
}

void Solver::onLogUpdate()
{
	timer_log_update.stop();
	t_log_update = steady_clock::now();
	if (line_to_log.empty())
		return;
	emit_message(line_to_log.text, MessageType::std, true, true);
	line_to_log.clear();
}

void Solver::onLogUpdateFrequencyChanged(UpdateFrequency frequency)
{
	frequency_log_update = frequency;
}

void Solver::onSolverMoveOrderChanged(SolverMoveOrder order)
{
	move_order = order;
}

std::list<MoveEntry> Solver::entries(Chess::Board* pos) const
{
	list<MoveEntry> entries;
	if (tree.empty() || tree.front()->moves.empty())
		return entries;
	if (!is_branch(pos, sol->opening, Line()))
		return entries;

	using namespace Chess;
	shared_ptr<Board> temp_board(BoardFactory::create(::variant::NAME));
	temp_board->setFenString(temp_board->defaultFenString());
	for (const auto& move : sol->opening)
		temp_board->makeMove(move);
	pMove t = tree.front();
	auto& history = pos->MoveHistory();
	for (int i = sol->opening.size(); i < history.size(); i++)
	{
		bool is_found = false;
		for (auto& m : t->moves) {
			if (temp_board->genericMove(history[i].move) == m->move()) {
				temp_board->makeMove(history[i].move);
				t = m;
				is_found = true;
				break;
			}
		}
		if (!is_found)
			return entries;
	}
	if (t->moves.empty())
		return entries;

	shared_ptr<set<Chess::Move>> legal_moves;
	if (temp_board->sideToMove() != our_color) {
		auto legal_moves_vector = temp_board->legalMoves();
		legal_moves = make_shared<set<Chess::Move>>(legal_moves_vector.begin(), legal_moves_vector.end());
	}
	bool skip_transp = (history.size() <= sol->opening.size()); // || is_branch(temp_board, board));

	auto esol_entries = sol->eSolutionEntries(temp_board);
	map<quint32, SolutionEntry> esol;
	transform(esol_entries.begin(), esol_entries.end(), std::inserter(esol, esol.end()),
	          [](const SolutionEntry& s) { return make_pair(s.pgMove, s); });

	bool is_all_solved = true;
	for (auto& m : t->moves)
	{
		auto move = m->move(temp_board);
		if (legal_moves)
			legal_moves->erase(move);
		QString san = temp_board->moveString(move, Board::StandardAlgebraic);
		auto it_esol = esol.find(m->pgMove);
		quint32 nodes = (it_esol == esol.end()) ? 0 : it_esol->second.nodes();
		entries.emplace_back(EntrySource::solver, san, m->pgMove, m->weight, nodes);
		if (it_esol != esol.end())
			esol.erase(it_esol);
		if (m->is_solved()) {
			if (to_copy_solution && m->weight == ESOLUTION_VALUE)
				entries.back().info = "sol";
			else if (m->size)
				entries.back().info = QString("S=%L1").arg(m->size);
			continue;
		}
		entries.back().info = "~"; // if not overridden
		is_all_solved = false;

		// Find transpositions
		if (skip_transp)
			continue;
		qint16 score_i = UNKNOWN_SCORE;
		QString san_i;
		temp_board->makeMove(move);
		if (temp_board->sideToMove() == our_color)
		{
			auto cached_move = get_existing(temp_board);
			if (cached_move) {
				score_i = cached_move->score();
				san_i = cached_move->san(temp_board);
			}
		}
		else
		{
			for (auto& opp_move : temp_board->legalMoves())
			{
				temp_board->makeMove(opp_move);
				auto cached_move = get_existing(temp_board);
				temp_board->undoMove();
				if (!cached_move) {
					score_i = UNKNOWN_SCORE;
					break;
				}
				if (score_i == UNKNOWN_SCORE || cached_move->score() < score_i) {
					score_i = cached_move->score();
					san_i = cached_move->san(temp_board);
				}
			}
		}
		temp_board->undoMove();
		if (score_i != UNKNOWN_SCORE) {
			qint16 score_i_1 = (score_i >= MATE_THRESHOLD) ? (score_i - 1) : score_i;
			entries.back().weight = reinterpret_cast<const quint16&>(score_i_1);
			entries.back().info = QString("~->%1 %2").arg(san_i).arg(entries.back().getScore(true));
		}
	}
	if (legal_moves && !legal_moves->empty()) {
		auto it_start = entries.cbegin();
		for (auto& m : *legal_moves) {
			auto pgMove = OpeningBook::moveToBits(temp_board->genericMove(m));
			QString san = temp_board->moveString(m, Board::StandardAlgebraic);
			auto it_esol = esol.find(pgMove);
			quint32 nodes = (it_esol == esol.end()) ? 0 : it_esol->second.nodes();
			entries.emplace(it_start, EntrySource::none, san, pgMove, reinterpret_cast<const quint16&>(UNKNOWN_SCORE), nodes);
			if (it_esol != esol.end())
				esol.erase(it_esol);
		}
	}
	else if (is_all_solved) {
		bool our_turn = board->sideToMove() == sol->winSide();
		if (our_turn)
			entries.sort(SolutionEntry::compare);
		else
			entries.sort(std::not_fn(SolutionEntry::compare));
	}
	return entries;
}

std::vector<MoveInfo> Solver::moveList(Chess::Board* pos) const
{
	vector<MoveInfo> moves;
	if (!pos)
		return moves;
	if (tree.empty() || tree.front()->moves.empty())
		return moves;
	if (!is_branch(pos, sol->opening, Line()))
		return moves;

	lock_guard<mutex> lock(pos->update_mutex);
	auto& history = pos->MoveHistory();
	moves.resize(history.size());
	using namespace Chess;
	shared_ptr<Board> temp_board(BoardFactory::create(::variant::NAME));
	temp_board->setFenString(temp_board->defaultFenString());
	int i = 0;
	for (const auto& move : sol->opening) {
		moves[i++].san = temp_board->moveString(move, Chess::Board::StandardAlgebraic);
		temp_board->makeMove(move);
	}
	pMove t = tree.front();
	for (i = sol->opening.size(); i < moves.size(); i++)
	{
		bool is_found = false;
		for (auto& m : t->moves)
		{
			if (temp_board->genericMove(history[i].move) == m->move())
			{
				moves[i].san = m->san(temp_board);
				temp_board->makeMove(history[i].move);
				if (m->is_solved()) {
					if (to_copy_solution && m->weight == ESOLUTION_VALUE)
						moves[i].info = "sol";
					else if (m->size)
						moves[i].info = QString("%1 S=%2").arg(m->getScore(true)).arg(nodes_with_suffix(m->size, false, 1));
				}
				else {
					moves[i].info = QString("~%1 S=%2").arg(m->getScore(true)).arg(nodes_with_suffix(m->size, false, 1));
				}
				t = m;
				is_found = true;
				break;
			}
		}
		if (!is_found)
			break;
	}
	for (; i < moves.size(); i++) {
		moves[i].san = temp_board->moveString(history[i].move, Chess::Board::StandardAlgebraic);
		temp_board->makeMove(history[i].move);
	}

	int max_len = 0;
	for (auto& m : moves)
		if (m.info.length() > max_len)
			max_len = m.info.length();
	if (max_len < 8)
		max_len++;
	for (auto& m : moves)
		m.info += QString(" ").repeated(max_len - m.info.length());
	return moves;
}

std::chrono::seconds Solver::log_update_time() const
{
	return (frequency_log_update == UpdateFrequency::always)      ? 0s
	    : (frequency_log_update == UpdateFrequency::frequently)   ? 10s
	    : (frequency_log_update == UpdateFrequency::infrequently) ? 300s
	                                                              : 60s;
}

void Solver::emit_message(const QString& message, MessageType type, bool force_no_warning, bool force_gui_update)
{
	if (!force_no_warning && type != MessageType::std && type != MessageType::success)
		num_warnings++;
	emit Message(message, type);
	update_gui(force_gui_update);
}

void Solver::update_gui(bool force)
{
	auto now = steady_clock::now();
	if (!force && (frequency_log_update == UpdateFrequency::never || now - t_gui_update < UPDATE_PERIOD))
		return;
	t_gui_update = now;
	qApp->processEvents();
}
