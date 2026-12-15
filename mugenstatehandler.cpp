#include <cstdio>
#include <cstdlib>
#include <vector>
#include <algorithm>
#include "mugenstatehandler.h"

#include <assert.h>

#include <prism/datastructures.h>
#include <prism/system.h>
#include <prism/stlutil.h>
#include <prism/log.h>
#include <prism/n3dsperf.h>

#include "playerdefinition.h"
#include "pausecontrollers.h"
#include "mugenassignmentevaluator.h"
#include "mugenstatecontrollers.h"
#include "playerhitdata.h"

using namespace std;

static struct {
	map<int, RegisteredMugenStateMachine> mRegisteredStates;
	int mActiveCoordinateP;
} gMugenStateHandlerData;

static void loadStateHandler(void* tData) {
	(void)tData;
	setProfilingSectionMarkerCurrentFunction();
	gMugenStateHandlerData.mRegisteredStates.clear();

	setActiveStateMachineCoordinateP(320);
}

int gDolmexicaDeferCount = 0;

static void unloadStateHandler(void* tData) {
	(void)tData;
	setProfilingSectionMarkerCurrentFunction();
	gMugenStateHandlerData.mRegisteredStates.clear();
}

// Imitate Mugen's state machine loop limit
#define STATE_MACHINE_CHANGE_STATE_LOOP_LIMIT 2500

typedef struct {
	RegisteredMugenStateMachine* mRegisteredState;
	DreamMugenState* mState;

	int mIsHitPaused;
	int mHasChangedState;
	int mIsSpecialState;   // -3, -2 or -1
} MugenStateControllerCaller;

static int isStateMachineInHitPause(RegisteredMugenStateMachine* tRegisteredState) {
	return !tRegisteredState->mIsInStoryMode && tRegisteredState->mPlayer && isPlayer(tRegisteredState->mPlayer) && isPlayerStateMachineHitPaused(tRegisteredState->mPlayer);
}

static int evaluateTrigger(DreamMugenStateControllerTrigger* tTrigger, DreamPlayer* tPlayer) {
	setProfilingSectionMarkerCurrentFunction();
	return evaluateDreamTrigger(&tTrigger->mAssignment, &tTrigger->mFastProgram, tPlayer);
}

static void updateSingleController(void* tCaller, void* tData) {
	setProfilingSectionMarkerCurrentFunction();
	MugenStateControllerCaller* caller = (MugenStateControllerCaller*)tCaller;
	DreamMugenStateController* controller = (DreamMugenStateController*)tData;
	
	if (!caller->mRegisteredState->mIsInStoryMode && caller->mRegisteredState->mPlayer && isPlayerDestroyed(caller->mRegisteredState->mPlayer)) return;
	if (caller->mHasChangedState) return;
	if (caller->mIsHitPaused && !controller->mIgnoreHitPause) return;
	// Persistence as in MUGEN (and Ikemen): persistent = n lets a controller
	// run at most once every n ticks (counted every tick it is reached,
	// whether its triggers hold or not); persistent = 0, once per state.
	// mAccessAmount is the ticks left before it may run again. Counted
	// as "once every n times the triggers held", New Kyouki's Y (a
	// projectile on every third tick, persistent = 2) threw half of them.
	// In states -3, -2 and -1 persistent counts for nothing: their
	// controllers run every tick their triggers hold, as MUGEN 1.1 does
	// (tried there: persistent = 0, 5 or none, each ran every tick).
	// Run once for the whole fight (as Ikemen does), Wonder Woman's damage
	// dampener reset (-3, persistent = 0) left all her hits after the first
	// combo at 15%.
	if (!caller->mIsSpecialState) {
		if (controller->mAccessAmount != INT16_MAX) {
			if (controller->mAccessAmount > INT16_MIN) controller->mAccessAmount--;
			if (controller->mAccessAmount > 0) return;
		}
		else return;
	}
	if (!evaluateTrigger(&controller->mTrigger, caller->mRegisteredState->mPlayer)) return;
	if (!caller->mIsSpecialState) controller->mAccessAmount = controller->mPersistence ? controller->mPersistence : INT16_MAX;

	DreamPlayer* target;
	switch (controller->mTarget)
	{
	case MUGEN_STATE_CONTROLLER_TARGET_PLAYER1:
		target = getRootPlayer(0);
		break;
	case MUGEN_STATE_CONTROLLER_TARGET_PLAYER2:
		target = getRootPlayer(1);
		break;
	default:
		target = caller->mRegisteredState->mPlayer;
	}

	caller->mHasChangedState = handleDreamMugenStateControllerAndReturnWhetherStateChanged(controller, target);
}

static DreamMugenStates* getCurrentStateMachineStates(RegisteredMugenStateMachine* tRegisteredState) {
	if (tRegisteredState->mIsUsingTemporaryOtherStateMachine) {
		return tRegisteredState->mTemporaryStates;
	}
	else {
		return tRegisteredState->mStates;
	}
}

static void applyRegisteredStateMachineStateChange(RegisteredMugenStateMachine* tRegisteredState, int tNewState, int tIsDeferringInit);
static void applyRegisteredStateMachineStateInit(RegisteredMugenStateMachine* e);

static void applyRegisteredStateMachinePendingStateChange(RegisteredMugenStateMachine* tRegisteredState) {
	tRegisteredState->mHasPendingStateChange = 0;
	if (tRegisteredState->mIsPendingStateChangeToOwnStates) {
		tRegisteredState->mIsUsingTemporaryOtherStateMachine = 0;
	}
	applyRegisteredStateMachineStateChange(tRegisteredState, tRegisteredState->mPendingStateChange, 0);
}

// The machine running its state -3 or -2 now: a change from there into the
// state it is in does not start that state over (see changeDreamHandledStateMachineState).
static RegisteredMugenStateMachine* gMachineInGlobalState;

static int isChangeIntoSameStateFromGlobalState(RegisteredMugenStateMachine* e, int tNewState) {
	return e == gMachineInGlobalState && !e->mHasPendingStateChange && tNewState == e->mState;
}

static void updateSingleStateUnguarded(RegisteredMugenStateMachine* tRegisteredState, int tState, int tForceOwnStates, int tIsHitPaused);

static void updateSingleState(RegisteredMugenStateMachine* tRegisteredState, int tState, int tForceOwnStates, int tIsHitPaused) {
	RegisteredMugenStateMachine* previous = gMachineInGlobalState;
	gMachineInGlobalState = (tState == -2 || tState == -3) ? tRegisteredState : NULL;
	updateSingleStateUnguarded(tRegisteredState, tState, tForceOwnStates, tIsHitPaused);
	gMachineInGlobalState = previous;
}

static void updateSingleStateUnguarded(RegisteredMugenStateMachine* tRegisteredState, int tState, int tForceOwnStates, int tIsHitPaused) {
	setProfilingSectionMarkerCurrentFunction();
	if (!tRegisteredState->mIsInStoryMode && tRegisteredState->mPlayer && (!isPlayer(tRegisteredState->mPlayer) || isPlayerDestroyed(tRegisteredState->mPlayer))) return;

	int changeStateAmount = 0;
	int isEvaluating = 1;
	while (isEvaluating) {
		if (!tRegisteredState->mIsInStoryMode) {
			if (tRegisteredState->mIsUsingTemporaryOtherStateMachine && !tForceOwnStates) {
				setActiveStateMachineCoordinateP(getPlayerCoordinateP(getPlayerOtherPlayer(tRegisteredState->mPlayer)));
			}
			else {
				setActiveStateMachineCoordinateP(getPlayerCoordinateP(tRegisteredState->mPlayer));
			}
		}
		DreamMugenStates* states = tForceOwnStates ? tRegisteredState->mStates : getCurrentStateMachineStates(tRegisteredState);
		if (!stl_map_contains(states->mStates, tState)) break;
		DreamMugenState* state = &states->mStates[tState];
		MugenStateControllerCaller caller;
		caller.mRegisteredState = tRegisteredState;
		caller.mState = state;
		caller.mIsHitPaused = tIsHitPaused;
		caller.mHasChangedState = 0;
		caller.mIsSpecialState = tState < 0;
		vector_map(&state->mControllers, updateSingleController, &caller);

		if (!caller.mHasChangedState) break;
		else {
			// A state change in a special state aborts the rest of that state, processing only for non-special ones
			if (tState < 0) break;
			// State changes made during a hitpause only take effect once the hitpause ends.
			if (tRegisteredState->mHasPendingStateChange) break;
			changeStateAmount++;
			if (changeStateAmount >= STATE_MACHINE_CHANGE_STATE_LOOP_LIMIT) {
				logWarningFormat("ID %d state machine stuck in loop (stopped after %d loops): %d -> %d. Aborting evaluation for this tick.", tRegisteredState->mID, STATE_MACHINE_CHANGE_STATE_LOOP_LIMIT, tRegisteredState->mPreviousState, tRegisteredState->mState);
				break;
			}
			tState = tRegisteredState->mState;
		}
	}
}

static void updateSingleStateMachineSpecialStates(RegisteredMugenStateMachine* tRegisteredState, int tIsHitPaused)
{
	// Helpers of helpertype = player run their root's states -3 and -2 too,
	// as in Ikemen: New Kyouki's helper that takes his hits is brought back
	// by his -2 (left in a state it does not have, he was frozen and took no
	// damage). The others do not (all of them did: helpers making helpers).
	if (!tRegisteredState->mIsInHelperMode)
	{
		if (!tRegisteredState->mIsUsingTemporaryOtherStateMachine)
		{
			updateSingleState(tRegisteredState, -3, 1, tIsHitPaused);
		}
		updateSingleState(tRegisteredState, -2, 1, tIsHitPaused);
	}
	if (!tRegisteredState->mIsInputControlDisabled && !tRegisteredState->mIsUsingTemporaryOtherStateMachine)
	{
		updateSingleState(tRegisteredState, -1, 1, tIsHitPaused);
	}
}

// The engine's walking, jumping or crouching from this tick's inputs: as in
// MUGEN (and Ikemen) a change of state the -3, -2 or -1 states made
// meanwhile wins over it. New Kyouki's -1 sends him back to standing while
// up or down is held (he has no jump nor crouch): jumping at once instead,
// he was jumping and landing over and over, flickering.
static void applyHardcodedPendingState(RegisteredMugenStateMachine* e, int tChangesBefore) {
	const int state = e->mHardcodedPendingState;
	e->mHardcodedPendingState = -1;
	if (state < 0) return;
	if (e->mStateChangeCount != tChangesBefore || e->mHasPendingStateChange) return;
	if (e->mIsInStoryMode || !e->mPlayer || !isPlayer(e->mPlayer) || isPlayerDestroyed(e->mPlayer)) return;
	// Crouching stops at once, as in MUGEN (see Ikemen's actionPrepare),
	// except from running (state 100), which slides into it.
	if (state == 10 && getPlayerState(e->mPlayer) != 100) setPlayerVelocityX(e->mPlayer, 0, getPlayerCoordinateP(e->mPlayer));
	// Buffered, as in Ikemen (its stateChange2 after state -1): the new state
	// runs once, below, the special states not again. Run at once, the -3,
	// -2 and -1 states ran twice that tick, the new state twice, and the
	// next tick none at all: a button pressed on the tick after crouching,
	// standing up or starting to walk was lost.
	changePlayerStateBeforeImmediatelyEvaluatingIt(e->mPlayer, state);
}

void setDreamHandledStateMachineHardcodedState(RegisteredMugenStateMachine* e, int tState)
{
	e->mHardcodedPendingState = tState;
}

int hasDreamHandledStateMachineHardcodedState(RegisteredMugenStateMachine* e)
{
	return e->mHardcodedPendingState >= 0;
}

// A state change made from outside the states (the engine's, as the
// compatibility below) runs the new state at once, inside this update: a
// loop of those is cut, as MUGEN stops a state machine stuck in a loop.
// Kept low for the 3DS's stack (Lei-lei went 0 -> a move ending in her
// missing state 59 -> 0 ... in one tick, and the stack ran out).
static int gStateMachineUpdateDepth;
static const int MAXIMUM_STATE_MACHINE_UPDATE_DEPTH = 64;

static void updateSingleStateMachineByReference(RegisteredMugenStateMachine* tRegisteredState, int tDoesIncrementTimeInState) {
	setProfilingSectionMarkerCurrentFunction();
	if (tRegisteredState->mIsPaused) return;
	if (gStateMachineUpdateDepth >= MAXIMUM_STATE_MACHINE_UPDATE_DEPTH) {
		logWarningFormat("State machine %d stuck in a loop of state changes, stopped in state %d.", tRegisteredState->mID, tRegisteredState->mState);
		return;
	}
	gStateMachineUpdateDepth++;
	assert(tRegisteredState->mIsInStoryMode || !isPlayerProjectile(tRegisteredState->mPlayer));

	// As in MUGEN (and Ikemen), a player's time in its state goes on after
	// its states have run, not before: the others see it a tick on once it
	// has run (Kung Fu Man's "enemy,time" a tick behind MUGEN's every tick),
	// and the tick a hit is made counts before that hit's pause (his 210
	// frozen at time 9, not 8). Story mode's machines as they were: before.
	const int isCountedAfter = !tRegisteredState->mIsInStoryMode;
	const int isNestedInItself = tRegisteredState->mIsBeingProcessed;
	const auto isHitPaused = isStateMachineInHitPause(tRegisteredState);
	if (!isHitPaused) {
		if (tRegisteredState->mHasPendingStateChange) {
			// A state change deferred during a hitpause takes effect after the pause has finished, starts at 0 for this tick
			applyRegisteredStateMachinePendingStateChange(tRegisteredState);
		}
		else if (tRegisteredState->mHasPendingStateInit) {
			// Put in this state by another player's TargetState: it starts now, at 0.
			applyRegisteredStateMachineStateInit(tRegisteredState);
		}
		else if (tDoesIncrementTimeInState && !isCountedAfter) {
			tRegisteredState->mTimeInState++;
		}
		if (!tRegisteredState->mIsInStoryMode && tRegisteredState->mPlayer && isPlayer(tRegisteredState->mPlayer)) {
			updatePlayerHitByTimesBeforeStates(tRegisteredState->mPlayer);
		}
	}

	tRegisteredState->mIsBeingProcessed = 1;
#ifdef __3DS__
	// [3DS] For the load log: the special states (-3, -2, -1) and the
	// current one, of each player and of the helpers.
	const char* specialPart = "other machines";
	const char* currentPart = "other machines";
	if (!tRegisteredState->mIsInStoryMode && tRegisteredState->mPlayer && isPlayer(tRegisteredState->mPlayer)) {
		DreamPlayer* player = tRegisteredState->mPlayer;
		const int isFirst = player->mRootID == 0;
		if (isPlayerHelper(player) || isPlayerProjectile(player)) {
			specialPart = currentPart = isFirst ? "P1 helpers" : "P2 helpers";
		}
		else {
			specialPart = isFirst ? "P1 states -3 -2 -1" : "P2 states -3 -2 -1";
			currentPart = isFirst ? "P1 current state" : "P2 current state";
		}
	}
	uint64_t partStart = getN3DSLogicPartTicks();
	const int changesBefore = tRegisteredState->mStateChangeCount;
	updateSingleStateMachineSpecialStates(tRegisteredState, isHitPaused);
	applyHardcodedPendingState(tRegisteredState, changesBefore);
	uint64_t partEnd = getN3DSLogicPartTicks();
	addN3DSLogicPartTicks(specialPart, partEnd - partStart);
	updateSingleState(tRegisteredState, tRegisteredState->mState, 0, isHitPaused);
	addN3DSLogicPartTicks(currentPart, getN3DSLogicPartTicks() - partEnd);
#else
	const int changesBefore = tRegisteredState->mStateChangeCount;
	updateSingleStateMachineSpecialStates(tRegisteredState, isHitPaused);
	applyHardcodedPendingState(tRegisteredState, changesBefore);
	updateSingleState(tRegisteredState, tRegisteredState->mState, 0, isHitPaused);
#endif
	tRegisteredState->mIsBeingProcessed = isNestedInItself;

	// Its time goes on now (see above): only in its outermost update, and
	// for one from outside its turn (a hit's state, run at once) as its turn
	// comes or at once if it is over (see updateDreamSingleStateMachineByID).
	if (isCountedAfter && !isNestedInItself && !isHitPaused && tDoesIncrementTimeInState) {
		tRegisteredState->mTimeInState++;
	}

	// [Compatibility] A character (not a helper) left in a state it does not
	// have, standing or crouching: nothing there takes it out (in MUGEN it
	// plays its move again until hit), so once the animation is over it is
	// back to standing or crouching, with control. Lei-lei's normal moves end
	// in state 59, which she does not have; her flips land in state 53, in
	// the air on the ground, also missing.
	// Only in the outermost update: the one it starts would do it again.
	DreamPlayer* p = tRegisteredState->mPlayer;
	if (gStateMachineUpdateDepth == 1 && !isHitPaused && !tRegisteredState->mIsInStoryMode && p && !tRegisteredState->mIsUsingTemporaryOtherStateMachine
		&& isPlayer(p) && !isPlayerDestroyed(p) && !isPlayerHelper(p) && !isPlayerProjectile(p)
		&& !stl_map_contains(tRegisteredState->mStates->mStates, tRegisteredState->mState)
		&& (getPlayerStateType(p) == MUGEN_STATE_TYPE_STANDING || getPlayerStateType(p) == MUGEN_STATE_TYPE_CROUCHING
			|| (getPlayerStateType(p) == MUGEN_STATE_TYPE_AIR && getPlayerPositionY(p, getPlayerCoordinateP(p)) >= 0))
		&& getPlayerAnimationTimeDeltaUntilFinished(p) >= 0) {
		const int crouching = getPlayerStateType(p) == MUGEN_STATE_TYPE_CROUCHING;
		logWarningFormat("Player %d left in nonexistant state %d at the end of its animation: back to %s, with control.", p->mRootID, tRegisteredState->mState, crouching ? "crouching" : "standing");
		setPlayerControl(p, 1);
		changePlayerState(p, crouching ? 11 : 0);
	}
	gStateMachineUpdateDepth--;
}

// Its player moves now that its states have run (see updatePlayerPhysicsAfterStates).
static void moveStateMachinePlayer(RegisteredMugenStateMachine* e) {
	if (e->mIsInStoryMode || !e->mPlayer) return;
	updatePlayerPhysicsAfterStates(e->mPlayer);
}

// Where the tick is: before the state machines run (the players' updates
// before them), running them, or after (hits, landing, guarding). A state
// change from outside the states runs the new state at once; the handler
// skips that machine's turn only if it had not had it yet this tick. After
// its turn, or after the handler, the next tick runs as ever: skipped, a
// landing, a guard or a hit took a tick more, and a button pressed then
// was lost.
enum StateHandlerTickPhase { STATE_HANDLER_BEFORE, STATE_HANDLER_RUNNING, STATE_HANDLER_AFTER };
static StateHandlerTickPhase gStateHandlerTickPhase = STATE_HANDLER_BEFORE;

void setDreamStateHandlerTickStart()
{
	gStateHandlerTickPhase = STATE_HANDLER_BEFORE;
}

// Run from outside its turn (a hit's state, at once), its time goes on as
// it would have after its turn: then, or at once if the turn is over.
static void countStateMachineTimeAfterOutsideUpdate(RegisteredMugenStateMachine* e) {
	if (e->mIsInStoryMode || e->mIsPaused || isStateMachineInHitPause(e)) return;
	e->mTimeInState++;
}

static void updateSingleStateMachine(void* tCaller, RegisteredMugenStateMachine& tData) {
	(void)tCaller;
	setProfilingSectionMarkerCurrentFunction();
	RegisteredMugenStateMachine* registeredState = &tData;
	registeredState->mHasRunThisTick = 1;
	registeredState->mTimeDilatationNow += registeredState->mTimeDilatation;
	int updateAmount = (int)registeredState->mTimeDilatationNow;
	registeredState->mTimeDilatationNow -= updateAmount;
	while (updateAmount--) {
		if (!registeredState->mWasUpdatedOutsideHandler) {
			updateSingleStateMachineByReference(registeredState, 1);
		}
		else {
			registeredState->mWasUpdatedOutsideHandler = 0;
			countStateMachineTimeAfterOutsideUpdate(registeredState);
		}
	}
	moveStateMachinePlayer(registeredState);
}

// The order the players and helpers run their states in each tick, as
// MUGEN's (and Ikemen's): those attacking first, then the players idle, the
// other players, the helpers idle and the other helpers; the ones made
// first first within each. New Kyouki's attacking helper reads his
// animation's step as it changes to another the same tick: run after him,
// it never saw it, and his teleport's drop hit nothing.
static int getStateMachineRunPriority(RegisteredMugenStateMachine& e) {
	if (e.mIsInStoryMode || !e.mPlayer) return 10;
	DreamPlayer* p = e.mPlayer;
	if (!isPlayer(p)) return 0;   // projectiles (not run) and the like
	const auto moveType = getPlayerStateMoveType(p);
	if (moveType == MUGEN_STATE_MOVE_TYPE_ATTACK) return 5;
	if (!isPlayerHelper(p)) return moveType == MUGEN_STATE_MOVE_TYPE_IDLE ? 4 : 3;
	return moveType == MUGEN_STATE_MOVE_TYPE_IDLE ? 2 : 1;
}

static void updateStateHandler(void* tData) {
	(void)tData;
	setProfilingSectionMarkerCurrentFunction();
	auto& machines = gMugenStateHandlerData.mRegisteredStates;
	if (machines.empty()) return;
	gStateHandlerTickPhase = STATE_HANDLER_RUNNING;
	for (auto& entry : machines) entry.second.mHasRunThisTick = 0;

	static std::vector<std::pair<int, int>> order;   // (priority, id)
	order.clear();
	for (auto& entry : machines) order.push_back(std::make_pair(getStateMachineRunPriority(entry.second), entry.first));
	std::stable_sort(order.begin(), order.end(), [](const std::pair<int, int>& a, const std::pair<int, int>& b) { return a.first > b.first; });
	const int lastKnownID = machines.rbegin()->first;

	for (const auto& entry : order) {
		const auto it = machines.find(entry.second);
		if (it == machines.end()) continue;   // gone meanwhile (a helper destroyed)
		updateSingleStateMachine(NULL, it->second);
	}
	// The ones made meanwhile (new helpers) run this tick too, in order,
	// their first tick at time 0.
	int lastRunID = lastKnownID;
	for (;;) {
		const auto it = machines.upper_bound(lastRunID);
		if (it == machines.end()) break;
		lastRunID = it->first;
		RegisteredMugenStateMachine& e = it->second;
		e.mHasRunThisTick = 1;
		if (e.mWasUpdatedOutsideHandler) {
			e.mWasUpdatedOutsideHandler = 0;
			countStateMachineTimeAfterOutsideUpdate(&e);
		}
		else {
			updateSingleStateMachineByReference(&e, 1);
		}
		moveStateMachinePlayer(&e);
	}
	gStateHandlerTickPhase = STATE_HANDLER_AFTER;
}

ActorBlueprint getDreamMugenStateHandler() {
	return makeActorBlueprint(loadStateHandler, unloadStateHandler, updateStateHandler);
}

RegisteredMugenStateMachine* registerDreamMugenStateMachine(DreamMugenStates * tStates, DreamPlayer* tPlayer, int tIsInStoryMode)
{
	auto id = stl_int_map_get_id();
	assert(gMugenStateHandlerData.mRegisteredStates.find(id) == gMugenStateHandlerData.mRegisteredStates.end());
	RegisteredMugenStateMachine& e = gMugenStateHandlerData.mRegisteredStates[id];
	e.mID = id;
	e.mIsInStoryMode = tIsInStoryMode;
	e.mStates = tStates;
	e.mIsUsingTemporaryOtherStateMachine = 0;
	e.mPreviousState = 0;
	e.mState = 0;
	e.mTimeInState = -1;
	e.mPlayer = tPlayer;
	e.mIsPaused = 0;
	e.mIsInHelperMode = 0;
	e.mIsInputControlDisabled = 0;
	e.mIsDisabled = 0;
	e.mWasUpdatedOutsideHandler = 0;
	e.mHasRunThisTick = 0;
	e.mIsBeingProcessed = 0;
	e.mHasPendingStateChange = 0;
	e.mPendingStateChange = 0;
	e.mIsPendingStateChangeToOwnStates = 0;
	e.mHasPendingStateInit = 0;
	e.mCurrentJugglePoints = 0;
	e.mHardcodedPendingState = -1;
	e.mStateChangeCount = 0;
	e.mTimeDilatationNow = 0.0;
	e.mTimeDilatation = 1.0;
	return &e;
}

RegisteredMugenStateMachine* registerDreamMugenStoryStateMachine(DreamMugenStates * tStates, StoryInstance* tInstance)
{
	auto e = registerDreamMugenStateMachine(tStates, (DreamPlayer*)tInstance, 1);
	setDreamRegisteredStateToHelperMode(e);
	setDreamRegisteredStateDisableCommandState(e);
	return e;
}

void removeDreamRegisteredStateMachine(RegisteredMugenStateMachine* e)
{
	assert(stl_map_contains(gMugenStateHandlerData.mRegisteredStates, e->mID));
	gMugenStateHandlerData.mRegisteredStates.erase(e->mID);
}

int isValidDreamRegisteredStateMachine(RegisteredMugenStateMachine* e)
{
	return stl_map_contains(gMugenStateHandlerData.mRegisteredStates, e->mID);
}

int getDreamRegisteredStateState(RegisteredMugenStateMachine* e)
{
	setProfilingSectionMarkerCurrentFunction();
	assert(stl_map_contains(gMugenStateHandlerData.mRegisteredStates, e->mID));
	return e->mState;
}

int getDreamRegisteredStatePreviousState(RegisteredMugenStateMachine* e)
{
	assert(stl_map_contains(gMugenStateHandlerData.mRegisteredStates, e->mID));
	return e->mPreviousState;
}

int isDreamRegisteredStateMachinePaused(RegisteredMugenStateMachine* e)
{
	assert(stl_map_contains(gMugenStateHandlerData.mRegisteredStates, e->mID));
	return e->mIsPaused;
}

void pauseDreamRegisteredStateMachine(RegisteredMugenStateMachine* e)
{
	assert(stl_map_contains(gMugenStateHandlerData.mRegisteredStates, e->mID));
	e->mIsPaused = 1;
}

void unpauseDreamRegisteredStateMachine(RegisteredMugenStateMachine* e)
{
	assert(stl_map_contains(gMugenStateHandlerData.mRegisteredStates, e->mID));
	if (e->mIsDisabled) return;
	e->mIsPaused = 0;
}

void setDreamRegisteredStateMachinePauseStatus(RegisteredMugenStateMachine* e, int tIsPaused)
{
	if (tIsPaused) pauseDreamRegisteredStateMachine(e);
	else unpauseDreamRegisteredStateMachine(e);
}

void disableDreamRegisteredStateMachine(RegisteredMugenStateMachine* e)
{
	assert(stl_map_contains(gMugenStateHandlerData.mRegisteredStates, e->mID));
	e->mIsDisabled = 1;
	pauseDreamRegisteredStateMachine(e);
}

int getDreamRegisteredStateJugglePoints(RegisteredMugenStateMachine* e)
{
	assert(stl_map_contains(gMugenStateHandlerData.mRegisteredStates, e->mID));
	return e->mCurrentJugglePoints;
}

int getDreamRegisteredStateTimeInState(RegisteredMugenStateMachine* e)
{
	assert(stl_map_contains(gMugenStateHandlerData.mRegisteredStates, e->mID));
	return e->mTimeInState;
}

void setDreamRegisteredStateTimeInState(RegisteredMugenStateMachine* e, int tTime)
{
	assert(stl_map_contains(gMugenStateHandlerData.mRegisteredStates, e->mID));
	e->mTimeInState = tTime;
}

void setDreamRegisteredStateToHelperMode(RegisteredMugenStateMachine* e)
{
	assert(stl_map_contains(gMugenStateHandlerData.mRegisteredStates, e->mID));
	e->mIsInHelperMode = 1;
}

void setDreamRegisteredStateToPlayerHelperMode(RegisteredMugenStateMachine* e)
{
	assert(stl_map_contains(gMugenStateHandlerData.mRegisteredStates, e->mID));
	e->mIsInHelperMode = 0;
}

void setDreamRegisteredStateDisableCommandState(RegisteredMugenStateMachine* e)
{
	assert(stl_map_contains(gMugenStateHandlerData.mRegisteredStates, e->mID));
	e->mIsInputControlDisabled = 1;
}

int hasDreamHandledStateMachineState(RegisteredMugenStateMachine* e, int tNewState)
{
	assert(stl_map_contains(gMugenStateHandlerData.mRegisteredStates, e->mID));	
	DreamMugenStates* states = getCurrentStateMachineStates(e);
	return stl_map_contains(states->mStates, tNewState);
}

int hasDreamHandledStateMachineStateSelf(RegisteredMugenStateMachine* e, int tNewState)
{
	assert(stl_map_contains(gMugenStateHandlerData.mRegisteredStates, e->mID));
	return stl_map_contains(e->mStates->mStates, tNewState);
}

int isInOwnStateMachine(RegisteredMugenStateMachine* e)
{
	assert(stl_map_contains(gMugenStateHandlerData.mRegisteredStates, e->mID));
	return !e->mIsUsingTemporaryOtherStateMachine;
}

static void resetSingleStateController(void* tCaller, void* tData) {
	(void)tCaller;
	DreamMugenStateController* controller = (DreamMugenStateController*)tData;
	controller->mAccessAmount = 0;
}

static void resetStateControllers(DreamMugenState* e) {
	vector_map(&e->mControllers, resetSingleStateController, NULL);
}

static void applyRegisteredStateMachineStateChange(RegisteredMugenStateMachine* e, int tNewState, int tIsDeferringInit)
{
	setProfilingSectionMarkerCurrentFunction();
	if (!e->mIsInStoryMode && e->mPlayer && isPlayer(e->mPlayer)) autoTurnPlayerOnStateChange(e->mPlayer);
	e->mStateChangeCount++;
	assert(stl_map_contains(gMugenStateHandlerData.mRegisteredStates, e->mID));
	{
		// this hangs on Dreamcast if we don't init it delayed
		static int tracePending = -1;
		if (tracePending < 0) tracePending = getenv("DOLMEXICA_TRACE_PENDING") ? 1 : 0;
		if (tracePending && e->mHasPendingStateChange && e->mPendingStateChange != tNewState) {
			printf("TRACE pending-clobbered: machine %d (state %d) pending change to %d (own=%d) overwritten by immediate change to %d\n",
				e->mID, e->mState, e->mPendingStateChange, e->mIsPendingStateChangeToOwnStates, tNewState);
			fflush(stdout);
		}
	}
	e->mHasPendingStateChange = 0; // changing state clears pending state changes
	{
		// For tests: DOLMEXICA_TRACE_STATES writes each state change.
		static int traceStates = -1;
		if (traceStates < 0) traceStates = getenv("DOLMEXICA_TRACE_STATES") ? 1 : 0;
		if (traceStates) printf("TRACE state: machine %d, %d -> %d (time %d)\n", e->mID, e->mState, tNewState, e->mTimeInState);
	}
	DreamMugenStates* states = getCurrentStateMachineStates(e);
	if (!stl_map_contains(states->mStates, tNewState)) {
		if (!e->mPlayer || e->mIsInStoryMode) {
			logWarningFormat("ID %d trying to change into nonexistant state %d. Ignoring.", e->mID, tNewState);
			return;
		}
		// A player still goes into it, as in MUGEN (and Ikemen): no
		// controllers to run there, its state type, move type and physics
		// as they were, hit definitions and move hits not kept (Lei-lei's
		// moves end in state 59, which she does not have; refused, the move
		// was started again 2500 times a frame).
		logWarningFormat("Player %d %d changed into nonexistant state %d (without controllers).", e->mPlayer->mRootID, e->mPlayer->mID, tNewState);
		e->mHasPendingStateInit = 0;
		e->mTimeInState = 0;
		e->mPreviousState = e->mState;
		e->mState = tNewState;
		resetPlayerMoveContactCounter(e->mPlayer);
		setPlayerMoveHitReset(e->mPlayer);
		resetPlayerHitCount(e->mPlayer);
		setHitDataInactive(e->mPlayer);
		return;
	}

	e->mTimeInState = 0;

	logFormat("%d %d->%d", e->mID, e->mState, tNewState);

	e->mPreviousState = e->mState;
	e->mState = tNewState;
	
	DreamMugenState* newState = &states->mStates[e->mState];
	resetStateControllers(newState);

	e->mHasPendingStateInit = 0;
	if (!e->mPlayer || e->mIsInStoryMode) return;
	if (tIsDeferringInit) {
		e->mHasPendingStateInit = 1;
		return;
	}
	applyRegisteredStateMachineStateInit(e);
}

// The statedef's own settings, as the state starts.
static void applyRegisteredStateMachineStateInit(RegisteredMugenStateMachine* e)
{
	e->mHasPendingStateInit = 0;
	DreamMugenStates* states = getCurrentStateMachineStates(e);
	if (!stl_map_contains(states->mStates, e->mState)) return;
	DreamMugenState* newState = &states->mStates[e->mState];

	resetPlayerMoveContactCounter(e->mPlayer);
	setPlayerStateType(e->mPlayer, newState->mType);
	setPlayerStateMoveType(e->mPlayer, newState->mMoveType);
	setPlayerPhysics(e->mPlayer, newState->mPhysics);

	int moveHitInfosPersist = hasPrismFlag(newState->mFlags, MUGEN_STATE_PROPERTY_MOVE_HIT_INFO_PERSISTENCE) ? evaluateDreamAssignmentAndReturnAsInteger(&newState->mDoMoveHitInfosPersist, e->mPlayer) : 0;
	if (!moveHitInfosPersist) {
		setPlayerMoveHitReset(e->mPlayer);
	}

	int hitCountPersists = hasPrismFlag(newState->mFlags, MUGEN_STATE_PROPERTY_HIT_COUNT_PERSISTENCE) ? evaluateDreamAssignmentAndReturnAsInteger(&newState->mDoesHitCountPersist, e->mPlayer) : 0;
	if (!hitCountPersists) {
		resetPlayerHitCount(e->mPlayer);
	}

	int hitDefinitionsPersist = hasPrismFlag(newState->mFlags, MUGEN_STATE_PROPERTY_HIT_DEFINITION_PERSISTENCE) ? evaluateDreamAssignmentAndReturnAsInteger(&newState->mDoHitDefinitionsPersist, e->mPlayer) : 0;
	if (!hitDefinitionsPersist) {
		setHitDataInactive(e->mPlayer);
	}

	if (hasPrismFlag(newState->mFlags, MUGEN_STATE_PROPERTY_CHANGING_ANIMATION)) {
		int anim = evaluateDreamAssignmentAndReturnAsInteger(&newState->mAnimation, e->mPlayer);
		changePlayerAnimation(e->mPlayer, anim);
	}

	if (hasPrismFlag(newState->mFlags, MUGEN_STATE_PROPERTY_CHANGING_CONTROL)) {
		int control = evaluateDreamAssignmentAndReturnAsInteger(&newState->mControl, e->mPlayer);
		setPlayerControl(e->mPlayer, control);
	}

	if (hasPrismFlag(newState->mFlags, MUGEN_STATE_PROPERTY_SETTING_VELOCITY)) {
		Vector3D vel = evaluateDreamAssignmentAndReturnAsVector3D(&newState->mVelocity, e->mPlayer);
		setPlayerVelocityX(e->mPlayer, vel.x, getActiveStateMachineCoordinateP());
		setPlayerVelocityY(e->mPlayer, vel.y, getActiveStateMachineCoordinateP());
	}

	if (hasPrismFlag(newState->mFlags, MUGEN_STATE_PROPERTY_ADDING_POWER)) {
		int power = evaluateDreamAssignmentAndReturnAsInteger(&newState->mPowerAdd, e->mPlayer);
		addPlayerPower(e->mPlayer, power);
	}

	if (hasPrismFlag(newState->mFlags, MUGEN_STATE_PROPERTY_JUGGLE_REQUIREMENT)) {
		e->mCurrentJugglePoints = evaluateDreamAssignmentAndReturnAsInteger(&newState->mJuggleRequired, e->mPlayer);
	}

	if (hasPrismFlag(newState->mFlags, MUGEN_STATE_PROPERTY_CHANGING_SPRITE_PRIORITY)) {
		int spritePriority = evaluateDreamAssignmentAndReturnAsInteger(&newState->mSpritePriority, e->mPlayer);
		setPlayerSpritePriority(e->mPlayer, spritePriority);
	}
}

static int isDeferringStateMachineStateChange(RegisteredMugenStateMachine* e) {
	return e->mIsBeingProcessed && isStateMachineInHitPause(e);
}

void changeDreamHandledStateMachineState(RegisteredMugenStateMachine* e, int tNewState)
{
	setProfilingSectionMarkerCurrentFunction();
	assert(stl_map_contains(gMugenStateHandlerData.mRegisteredStates, e->mID));
	// From state -3 or -2, into the state it is in: kept going (its Time
	// not back to 0 every tick). New Kyouki's -2 puts his hit-taking helper
	// in its state each tick, and he takes a hit's damage while that
	// helper's Time is 0: each hit was taken again every tick.
	if (isChangeIntoSameStateFromGlobalState(e, tNewState)) return;
	if (isDeferringStateMachineStateChange(e)) {
		extern int gDolmexicaDeferCount; gDolmexicaDeferCount++;
		// this hangs on Dreamcast if we don't init it delayed
		static int tracePending = -1;
		if (tracePending < 0) tracePending = getenv("DOLMEXICA_TRACE_PENDING") ? 1 : 0;
		if (tracePending && e->mHasPendingStateChange && e->mPendingStateChange != tNewState) {
			printf("TRACE pending-replaced: machine %d (state %d) pending %d replaced by pending %d\n",
				e->mID, e->mState, e->mPendingStateChange, tNewState);
			fflush(stdout);
		}
		e->mHasPendingStateChange = 1;
		e->mPendingStateChange = tNewState;
		e->mIsPendingStateChangeToOwnStates = 0;
		return;
	}
	applyRegisteredStateMachineStateChange(e, tNewState, 0);
}

void changeDreamHandledStateMachineStateToOtherPlayerStateMachine(RegisteredMugenStateMachine* e, RegisteredMugenStateMachine* tBorrowState, int tNewState)
{
	assert(stl_map_contains(gMugenStateHandlerData.mRegisteredStates, e->mID));
	assert(stl_map_contains(gMugenStateHandlerData.mRegisteredStates, tBorrowState->mID));
	e->mIsUsingTemporaryOtherStateMachine = 1;
	e->mTemporaryStates = tBorrowState->mStates;
	e->mHasPendingStateChange = 0;
	applyRegisteredStateMachineStateChange(e, tNewState, 0);
}

// TargetState, as in MUGEN (and Ikemen's stateChange1): the target's state
// number changes now, its statedef's settings wait for its own turn (see
// updateSingleStateMachineByReference), so of several TargetStates in a
// tick only the last one's count. New Kyouki's 8902 sends his opponent to
// 8903 and 8905 (velset -1, -22) and his 8904 then to 5175: it stays where
// it is in MUGEN; it flew off the top of the screen.
void changeDreamHandledStateMachineStateToOtherPlayerStateMachineWithoutInit(RegisteredMugenStateMachine* e, RegisteredMugenStateMachine* tBorrowState, int tNewState)
{
	assert(stl_map_contains(gMugenStateHandlerData.mRegisteredStates, e->mID));
	assert(stl_map_contains(gMugenStateHandlerData.mRegisteredStates, tBorrowState->mID));
	changeDreamHandledStateMachineStateToBorrowedStatesWithoutInit(e, tBorrowState->mStates, tNewState);
}

void changeDreamHandledStateMachineStateToBorrowedStatesWithoutInit(RegisteredMugenStateMachine* e, DreamMugenStates* tBorrowedStates, int tNewState)
{
	assert(stl_map_contains(gMugenStateHandlerData.mRegisteredStates, e->mID));
	e->mIsUsingTemporaryOtherStateMachine = 1;
	e->mTemporaryStates = tBorrowedStates;
	e->mHasPendingStateChange = 0;
	applyRegisteredStateMachineStateChange(e, tNewState, 1);
}

void changeDreamHandledStateMachineStateToOwnStateMachine(RegisteredMugenStateMachine* e, int tNewState)
{
	assert(stl_map_contains(gMugenStateHandlerData.mRegisteredStates, e->mID));
	if (!e->mIsUsingTemporaryOtherStateMachine && isChangeIntoSameStateFromGlobalState(e, tNewState)) return;
	if (isDeferringStateMachineStateChange(e)) {
		e->mHasPendingStateChange = 1;
		e->mPendingStateChange = tNewState;
		e->mIsPendingStateChangeToOwnStates = 1;
		return;
	}
	e->mIsUsingTemporaryOtherStateMachine = 0;
	applyRegisteredStateMachineStateChange(e, tNewState, 0);
}

void changeDreamHandledStateMachineStateToOwnStateMachineWithoutChangingState(RegisteredMugenStateMachine* e)
{
	assert(stl_map_contains(gMugenStateHandlerData.mRegisteredStates, e->mID));
	e->mIsUsingTemporaryOtherStateMachine = 0;
}

void setDreamHandledStateMachineSpeed(RegisteredMugenStateMachine* e, float tSpeed)
{
	if (!stl_map_contains(gMugenStateHandlerData.mRegisteredStates, e->mID)) return;
	e->mTimeDilatation = tSpeed;
}

void updateDreamSingleStateMachineByID(RegisteredMugenStateMachine* e, int tDoesIncrementTimeInState) {
	assert(stl_map_contains(gMugenStateHandlerData.mRegisteredStates, e->mID));
	const int isNestedInItself = e->mIsBeingProcessed;
	updateSingleStateMachineByReference(e, tDoesIncrementTimeInState);
	if (gStateHandlerTickPhase == STATE_HANDLER_BEFORE) e->mWasUpdatedOutsideHandler = 1;
	else if (gStateHandlerTickPhase == STATE_HANDLER_RUNNING) e->mWasUpdatedOutsideHandler = !e->mHasRunThisTick;
	else e->mWasUpdatedOutsideHandler = 0;
	// From inside its own states the update it is in counts it; with its
	// turn to come, the turn does.
	if (!tDoesIncrementTimeInState && !isNestedInItself && !e->mWasUpdatedOutsideHandler) {
		countStateMachineTimeAfterOutsideUpdate(e);
	}
}

void setDreamSingleStateMachineToUpdateAgainByID(RegisteredMugenStateMachine* e)
{
	assert(stl_map_contains(gMugenStateHandlerData.mRegisteredStates, e->mID));
	updateSingleStateMachineByReference(e, 1);
	e->mWasUpdatedOutsideHandler = 0;
}

void resetDreamRegisteredStateMachineControllerPersistence(RegisteredMugenStateMachine* e)
{
	assert(stl_map_contains(gMugenStateHandlerData.mRegisteredStates, e->mID));
	for (auto& statePair : e->mStates->mStates) {
		resetStateControllers(&statePair.second);
	}
	e->mHasPendingStateChange = 0;
}

int getActiveStateMachineCoordinateP()
{
	return gMugenStateHandlerData.mActiveCoordinateP;
}

void setActiveStateMachineCoordinateP(int tCoordinateP)
{
	gMugenStateHandlerData.mActiveCoordinateP = tCoordinateP;
}
