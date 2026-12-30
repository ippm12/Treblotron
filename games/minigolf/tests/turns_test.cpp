#include "fixtures/golf_fixture.hpp"
#include <stdexcept>

void test_turns()
{
    GolfFixture fixture;
    [[maybe_unused]] auto& g=fixture.game;
    [[maybe_unused]] auto& course=fixture.course;
    [[maybe_unused]] auto& base=fixture.base;
    {
        g.m_players.resize(3);
        g.m_course=course;
        g.buildCurrentHole();
        g.beginNextTurn();
        auto finish=[&](uint8_t player, uint8_t strokes) {
            assert(g.m_currentPlayer==player && g.m_throwsRemainingInTurn==3);
            g.m_players[player].strokes[g.m_currentHole]=strokes;
            g.holeOutPlayer(player);
            g.onBallSettled();
            g.onDartsCollected();
        };
        finish(0,3); finish(1,1); finish(2,3);
        assert(g.roundScore(1).relative==-2 && g.roundScore(0).relative==0);
        g.advanceToNextHole(); g.beginNextTurn();
        // Player 1 earned honors and keeps them when player 0 ties.
        finish(1,2); finish(2,3); finish(0,2);
        g.advanceToNextHole(); g.beginNextTurn();
        // Player 1 still leads overall, but 2 teed off before fellow low scorer 0.
        finish(1,3); finish(2,2); finish(0,2);
        g.advanceToNextHole(); g.beginNextTurn();
        assert(g.m_currentPlayer==2 && g.m_players[2].hasSpawned);
    }
    {
        prepare(g,base);
        g.m_phase=Phase::Aiming;
        g.m_options.holeCount=3;
        g.m_course.holes[0].par=5;
        auto& p=g.m_players[0];
        p.strokes[0]=4;
        p.strokes[3]=8; p.finishedHole[3]=true; // Outside the selected round.
        assert(g.roundScore(0).completed==0 && g.roundScore(0).relative==0);
        p.finishedHole[0]=true;
        assert(g.roundScore(0).strokes==4 && g.roundScore(0).relative==-1);
        p.strokes[1]=STROKE_CAP; p.finishedHole[1]=true;
        g.m_course.holes[1].par=3;
        assert(g.roundScore(0).relative==4 && g.roundScore(0).completed==2);
        assert(g.roundScore(1).strokes==0);

        g.onKeyDown(SDLK_TAB); g.onKeyDown(SDLK_TAB);
        assert(g.m_scorecardOpen);
        g.onKeyUp(SDLK_TAB);
        assert(g.m_scorecardOpen);
        g.onMouseClick(1600,835,1);
        assert(!g.m_scorecardOpen);
        g.onGamepadButton(SDL_GAMEPAD_BUTTON_NORTH,true);
        assert(g.m_scorecardOpen);
        *g.m_scorecardPressedAt-=500;
        g.onGamepadButton(SDL_GAMEPAD_BUTTON_NORTH,false);
        assert(!g.m_scorecardOpen && g.m_phase==Phase::Aiming);
        g.m_phase=Phase::GameOver;
        g.onKeyDown(SDLK_TAB);
        g.onKeyDown(SDLK_RIGHT);
        assert(!g.m_scorecardOpen && g.m_gameOverCursor==1);
        g.onGamepadButton(SDL_GAMEPAD_BUTTON_DPAD_LEFT,true);
        assert(g.m_gameOverCursor==0);
        g.m_options={};
    }
    // Same third stroke and pickup, both before and after the ball settles.
    // Rotate through the roster and back to the starting player.
    for(int count:{1,2,4}) for(bool early:{false,true}) {
        g.teardownCurrentHole();
        g.m_players.clear(); g.m_players.resize(count);
        g.m_course=course; g.m_currentHole=0;
        g.buildCurrentHole(); g.beginNextTurn();
        for(int turn=0;turn<count;++turn) {
            assert(g.m_currentPlayer==turn && g.canMarkMiss());
            g.onMissedThrow(); g.onMissedThrow();
            g.onDartPositionCalculated(0,.02f);
            g.update(0);
            assert(g.awaitingCollection());
            if(early) {
                g.onDartsCollected();
                assert(!g.awaitingCollection());
                assert(g.getBarInfo().statusText=="Ball moving");
            }
            int frame=0;
            // A settled final shot keeps BallInMotion until collection.
            while(frame<240 && !g.m_waitingForCollect && g.m_phase==Phase::BallInMotion) {
                g.update(1.f/60);
                ++frame;
            }
            assert(frame<240);
            if(!early) {
                assert(g.m_waitingForCollect);
                g.onDartsCollected();
            }
            assert(g.m_phase==Phase::Aiming);
            assert(g.m_currentPlayer==(turn+1)%count);
            assert(g.m_throwsRemainingInTurn==3 && !g.awaitingCollection());
            assert(g.m_players[turn].strokes[0]==3);
        }
        g.onDartPositionCalculated(0,.02f);
        g.update(0);
        assert(g.m_players[0].strokes[0]==4);
    }
    {
        prepare(g,base);
        g.m_phase=Phase::Aiming;
        const auto start=position(g);
        assert(g.canMarkMiss());
        for(int i=0;i<4;++i) g.onMissedThrow();
        assert(g.m_players[0].strokes[0]==3 && g.awaitingCollection() && !g.canMarkMiss());
        assert(near(position(g).x,start.x) && near(position(g).y,start.y));
        assert(near(getBodySpeedPx(*g.m_world,g.m_players[0].ballBody),0));
        g.onDartsCollected();
        assert(g.m_currentPlayer==1 && g.m_throwsRemainingInTurn==3);
    }
    {
        // Cross the +/-180 seam. At the wire the direction is exact. Outside
        // it, the full-power impulse and displayed aim share the sampled angle.
        bool left=false, right=false;
        SDL_srand(42);
        for(int i=0;i<33;++i) {
            prepare(g,base);
            g.m_phase=Phase::Aiming;
            g.processDart({179.f, i==0 ? 1.f : 1.03f});
            assert((g.m_mishitTimer>0) == (i>0));
            const auto velocity=b2Body_GetLinearVelocity(g.m_players[0].ballBody);
            const float delta=std::remainder(std::atan2(g.m_aimArrowDirY,g.m_aimArrowDirX)*180.f/3.14159265f-179.f,360.f);
            assert(near(getBodySpeedPx(*g.m_world,g.m_players[0].ballBody),750.f));
            assert(near(velocity.x,7.5f*g.m_aimArrowDirX) && near(velocity.y,7.5f*g.m_aimArrowDirY));
            if(i==0) assert(near(delta,0));
            assert(std::abs(delta)<=45.001f);
            left |= delta < -30.f;
            right |= delta > 30.f;
            g.onMissedThrow();
            assert(!g.canMarkMiss() && g.m_players[0].strokes[0]==1);
        }
        assert(left && right);
    }
    {
        // An input received during motion must not become the next player's
        // first shot, including the frame that settles the previous ball.
        prepare(g,base);
        g.m_throwsRemainingInTurn=0;
        g.m_settleTimer=1.0f;
        g.onDartPositionCalculated(0,0.2f);
        g.update(0);
        assert(g.m_currentPlayer == 0 && g.m_waitingForCollect);
        for(int frame=0; frame<120; ++frame) g.update(1.0f/60);
        assert(g.m_currentPlayer == 0);
        g.onDartsCollected();
        assert(g.m_currentPlayer==1 && g.m_phase==Phase::Aiming);
        g.update(0);
        assert(g.m_players[1].strokes[0]==0);
        // A fresh input after the handoff still works.
        g.onDartPositionCalculated(0,0.2f);
        g.update(0);
        assert(g.m_players[1].strokes[0]==1);
    }
    for(int blocked=0;blocked<3;++blocked) {
        prepare(g,base);
        g.m_phase=Phase::Aiming;
        auto& p=g.m_players[0];
        if(blocked==0) p.hazardTimer=1;
        if(blocked==1) p.pendingReturn=true;
        if(blocked==2) setBodyVelocityPx(*g.m_world,p.ballBody,100,0);
        assert(!g.canMarkMiss());
        g.onMissedThrow();
        g.onDartPositionCalculated(0,0.2f);
        g.update(0);
        DartPosition queued;
        assert(!g.popDartPosition(queued));
        assert(p.strokes[0]==0);
    }
    {
        // Collecting after two small putts must finish only the original turn.
        g.teardownCurrentHole(); g.m_players.clear(); g.m_players.resize(3);
        g.m_course=course; g.m_currentHole=0; g.buildCurrentHole(); g.beginNextTurn();
        g.processDart({0,0.01f});
        for(int frame=0;frame<180;++frame) g.update(1.0f/60);
        g.processDart({180,0.01f});
        for(int frame=0;frame<180;++frame) g.update(1.0f/60);
        assert(g.m_players[0].strokes[0]==2 && g.m_throwsRemainingInTurn==1);
        g.onDartsCollected();
        g.update(0);
        if(g.m_players[0].strokes[0]!=3 || g.m_players[1].strokes[0]!=0 ||
           g.m_players[2].strokes[0]!=0 || g.m_currentPlayer!=1 || g.m_players[2].hasSpawned) {
            std::cerr << "COLLECT REGRESSION: scores " << int(g.m_players[0].strokes[0])
                << "," << int(g.m_players[1].strokes[0]) << "," << int(g.m_players[2].strokes[0])
                << " current=" << int(g.m_currentPlayer) << "\n";
            throw std::runtime_error("collect regression");
        }
        // Player 2 has three bounce-outs. Collecting the empty board must
        // hand off to player 3 with their complete throw budget.
        g.onDartsCollected();
        g.update(0);
        assert(g.m_currentPlayer == 2 && g.m_players[1].strokes[0] == 3);
        assert(g.m_players[2].strokes[0] == 0 && g.m_throwsRemainingInTurn == 3);
    }
    {
        // The hand gesture arrives while the first putt is still rolling.
        prepare(g,base);
        g.m_phase = Phase::Aiming;
        g.processDart({0,0.01f});
        g.onDartsCollected();
        assert(g.m_currentPlayer == 0 && g.m_phase == Phase::BallInMotion);
        for(int frame=0; frame<240; ++frame) g.update(1.0f/60);
        assert(g.m_players[0].strokes[0] == 3);
        assert(g.m_currentPlayer == 1 && g.m_throwsRemainingInTurn == 3);
        assert(g.m_players[1].strokes[0] == 0);
    }
    // Exercise the real update/turn path, including bodies removed mid-turn.
    for(int count:{1,2,6}) {
        g.teardownCurrentHole(); g.m_players.resize(count);
        g.m_course=course; g.m_currentHole=0; g.buildCurrentHole();
        unsigned random=12345;
        for(int frame=0;frame<20000 && g.m_phase!=Phase::GameOver;++frame) {
            if(g.m_waitingForCollect) g.onDartsCollected();
            if(g.m_phase==Phase::Aiming && frame%30==0) {
                random=random*1664525u+1013904223u;
                const float x=static_cast<float>(random%2001)/1000-1;
                random=random*1664525u+1013904223u;
                const float y=static_cast<float>(random%2001)/1000-1;
                g.processDart({x,y});
            }
            g.update(1.0f/60);
        }
    }
}
