#ifndef SOLVER_H
#define SOLVER_H

#include "solution.h"
#include "board/move.h"
#include "board/board.h"
#include "positioninfo.h"

#include <QString>
#include <QStringList>
#include <QPointer>
#include <QTimer>

#include <memory>
#include <list>
#include <map>
#include <set>
#include <vector>
#include <tuple>
#include <string>
#include <functional>
#include <chrono>
#include <limits>


struct SolutionEntry;


constexpr static int8_t NO_ALT_STEPS = std::numeric_limits<int8_t>::lowest();


struct LIB_EXPORT SolverState
{
	SolverState(bool to_force_solver = false, int8_t alt_steps = NO_ALT_STEPS, int16_t score_to_beat = -MATE_VALUE);
	bool is_alt() const;

	bool to_force_solver;
	int8_t alt_steps;
	uint8_t num_winning_moves;
	int16_t score_to_beat;
	int16_t score_to_skip;
};

struct LIB_EXPORT SolverSettings
{
	bool show_gui;
	int min_score;
	int std_engine_time;
	int add_engine_time;
	int add_engine_time_to_ensure_winning_sequence;
	int max_search_time;
	bool dont_lose_winning_sequence;
	bool to_reensure_winning_sequence;
	int score_to_add_time;
	int max_depth;
	int multiPV_stop_time;
	int multiPV_2_num;
	int multiPV_2_stop_time;
	int multiPV_boost_depth;
	int multiPV_stop_score;
	quint32 multiPV_threshold_time;
	qint16 score_limit;
	int proof_time;
};

//struct LIB_EXPORT SolverStep
//{
//	SolverMove move;
//	SolverState info;
//};

struct LIB_EXPORT SolverSession
{
	bool is_multi_boost;
	bool is_super_boost;
	bool is_endgame;
	int move_score;
	int alt_step;
	bool to_clear_hash = false; // the engine's hash is cleared before the search
};

struct LIB_EXPORT SolverEvalResult
{
	void clear();
	bool empty() const;

	std::shared_ptr<SolutionEntry> data;
	Chess::Move move;
	bool is_only_move;
};

struct LIB_EXPORT ProofRequest
{
	Chess::Move move;
	int mate;
	int effort = 1; // the node budget of the proof and the node limit of its searches are multiplied by it
};

constexpr static quint64 PROOF_SEARCH_NODES = 1'500'000; // the engine's default node limit of the searches of a proof
constexpr static int PROOF_RETRY_EFFORT = 10; // a failed proof is retried with larger limits (see ProofRequest)

enum class SolverMode
{
	Standard,
	Copy_Watkins,
	Copy_Watkins_Override,
	Copy_Watkins_EG
};


struct Transposition;
using MapT = std::map<uint64_t, std::shared_ptr<Transposition>>;

struct LIB_EXPORT Transposition
{
	Transposition(quint32 num_nodes, MapT& sub_saved_positions, MapT& sub_trans_positions, qint16 score);
	
	quint32 num_nodes;
	MapT sub_saved_positions;
	MapT sub_trans_positions;
	qint16 score;
};

struct LIB_EXPORT MoveInfo
{
	QString san;
	QString info;
};


class LIB_EXPORT Solver : public QObject
{
	Q_OBJECT

	class stopProcessing : public std::exception
	{};

public:
	enum class Status
	{
		idle, 
		solving, 
		waitingEval,
		waitingProof,
		postprocessing
	};

	using pMove = std::shared_ptr<SolverMove>;
	using pcMove = std::shared_ptr<const SolverMove>;
	using pBoard = std::shared_ptr<Chess::Board>;

public:
	Solver(std::shared_ptr<Solution> solution);
	~Solver();

	std::shared_ptr<Solution> solution() const;
	const SolverSettings& settings() const;
	bool isCurrentLine(pBoard pos) const;
	bool isCurrentLine(Chess::Board* pos) const;
	bool isCurrentBranch(pBoard pos) const;
	bool isCurrentBranch(Chess::Board* pos) const;
	Chess::Side sideToWin() const;
	std::shared_ptr<SolverSession> whatToSolve() const;
	std::shared_ptr<ProofRequest> whatToProve() const;
	pBoard positionToSolve() const;
	bool isSolving() const;
	bool isBusy() const;
	std::list<MoveEntry> entries(Chess::Board* board) const;
	std::vector<MoveInfo> moveList(Chess::Board* board) const;

	void start(Chess::Board* new_pos, std::function<void(QString)> message, SolverMode mode);
	void stop();
	bool save(pBoard pos, Chess::Move move, std::shared_ptr<SolutionEntry> data, bool is_only_move, bool is_multi_pos);
	void saveOverride(Chess::Board* pos, std::shared_ptr<SolutionEntry> data);
	void process(pBoard pos, Chess::Move move, std::shared_ptr<SolutionEntry> data, bool is_only_move);
	void processProof(const QStringList& lines, uint8_t engine_version);

signals:
	void Message(const QString& message, MessageType type = MessageType::std);
	void clearLog();
	void evaluatePosition();
	void provePosition();
	void updateCurrentSolution();
	void solvingStatusChanged();
	void newDataEvaluated(quint64 key);

public slots:
	void onLogUpdate();
	void onLogUpdateFrequencyChanged(UpdateFrequency frequency);
	void onSolverMoveOrderChanged(SolverMoveOrder move_order);

protected:
	void init();
	void set_mode(SolverMode mode);
	void set_level(bool upper_level);
	void start(pBoard start_pos, std::function<void(QString)> message, SolverMode mode, bool upper_level = true);
	void process_move(std::vector<pMove>& tree, SolverState& info);
	void update_existing(pMove& move);
	void analyse_position(SolverMove& move, SolverState& info);
	void find_solution(SolverMove& move, SolverState& info, pMove& best_move);
	void evaluate_position(SolverMove& move, SolverState& info, pMove& best_move, pMove& solver_move, std::shared_ptr<SolutionEntry>& engine_entry);
	pMove get_only_move(SolverMove& move, SolverState& info);
	pMove get_engine_move(SolverMove& move, SolverState& info, bool is_super_boost, bool to_force_search = false);
	bool is_research_needed(const SolverMove& move, const SolverState& info) const;
	void research_after_subtree(SolverMove& move, const SolverMove& solved_move, SolverState& info, const char* reason);
	void research_transposition(SolverMove& move, const SolverMove& solved_move, SolverState& info, int num_forced_moves = 0);
	pMove get_proven_move(const SolverMove& move) const;
	QString prove(const SolutionEntry& move, int effort = 1);
	QString save_proof(const QStringList& lines, int mate, uint8_t engine_version);
	bool is_proof_needed(const std::shared_ptr<SolutionEntry>& engine_entry, const pMove& best_move) const;
	void update_max_move(int16_t score, QString move_sequence = "");
	bool is_stop_move(const SolverMove& m, const SolverState& info) const;
	pMove get_existing(pBoard board) const;
	pMove get_solution_move() const;
	pMove get_esolution_move() const;
	pMove get_alt_move() const;
	pMove get_saved() const;
	pMove find_cached_move() const;
	void add_existing(const SolverMove& move, bool is_stop_move);
	void set_max_num_moves(int16_t num_moves);
	bool to_log_max_line();
	void save_data(pcMove move, bool to_save = true);
	void save_alt(pcMove move);
	bool create_book(pMove tree_front, int num_opening_moves);
	void save_book(const QString& book_path);
	std::tuple<quint32, qint16, MapT, MapT> prepare_moves(pMove& move);
	void correct_score(qint16& score, qint16 sub_score, bool is_their_turn, pMove& m);
	void expand_positions(MapT& saved_positions, MapT& transpositions);
	void emit_message(const QString& message, MessageType type = MessageType::std, bool force_no_warning = false, bool force_gui_update = false);
	std::chrono::seconds log_update_time() const;
	void update_gui(bool force = false);

protected:
	std::shared_ptr<Solution> sol;
	pBoard board;
	std::map<uint64_t, int16_t> skip_branches;
	Chess::Side our_color;
	std::vector<pMove> tree;
	SolverState tree_state;
	Status status;
	int16_t max_num_moves;
	int num_max_lines; // "MAX" lines logged for max_num_moves
	int max_lines_per_mate;
	std::map<uint64_t, quint64> positions;
	std::set<uint64_t> trans;
	std::map<uint64_t, quint64> new_positions;
	std::map<uint64_t, qint16> researched_positions; // research_after_subtree(): the expected score
	std::map<uint64_t, qint16> failed_restores; // get_engine_move(): the expected score the engine has failed to restore
	uint64_t refuted_key = 0; // find_solution(): the position whose engine move failed its proof (its saved move is ignored)
	bool to_clear_engine_hash = false; // the next engine search starts with an empty hash
	std::shared_ptr<SolverSession> solver_session;
	SolverEvalResult eval_result;
	std::shared_ptr<SolutionEntry> engine_result; // of the last engine search
	std::shared_ptr<ProofRequest> proof_request;
	std::shared_ptr<QStringList> proof_result;
	uint8_t proof_engine_version;
	MapT prepared_transpositions;
	std::vector<EntryRow> all_entries;

	QTimer timer_log_update;
	UpdateFrequency frequency_log_update;
	SolverMoveOrder move_order;
	std::chrono::steady_clock::time_point t_log_update;
	std::chrono::steady_clock::time_point t_gui_update;
	LineToLog line_to_log;
	quint64 last_engine_key;

private:
	bool to_copy_solution;
	bool to_allow_override_when_copying;
	bool only_upper_level;
	bool is_final_assembly;
	bool to_research_after_subtree;
	qint16 limit_win;
	int min_winning_sequence;
	bool check_depth_limit;
	bool to_fix_engine_v0;
	bool force_cached_transpositions;
	qint16 score_hard_limit;
	int solver_score;
	int min_diff_to_select_engine_move;
	int max_alt_steps;
	int solver_stop_score;
	int min_depth;
	bool evaluate_endgames;
	qint16 endgame5_score_limit;
	bool to_recheck_endgames;
	int rechecked_good_endgames;
	std::list<QString> rechecked_bad_endgames;
	std::map<std::string, int> TBs_needed;
	int update_step;
	size_t max_num_iterations;
	bool is_solver_Watkins;
	bool use_book_to_select_alts;
	bool to_save_extended_solution;
	bool to_save_null_in_extended_solution;
	bool to_copy_only_moves;
	bool to_save_only_moves;
	bool to_save_endgames;
	bool to_update_max_only_when_finish;
	bool to_print_all_max;
	// Positions
	size_t num_processed;
	size_t num_moves_from_solver;
	size_t num_evaluated_endgames;
	bool is_solver_path;
	size_t num_new_moves;
	size_t num_warnings;
	// Proofs
	size_t num_proofs;
	size_t num_proven_replies;
	size_t num_proof_replies;
	size_t num_proof_positions;
	size_t num_proof_positions_solved; // proven after the solver had solved them in this run
	size_t num_proven_moves;
	size_t num_suboptimal_warnings; // not shown: caused by num_proof_positions_solved

protected:
	// Settings
	SolverSettings s;

	friend class Evaluation;
};

#endif // SOLVER_H
