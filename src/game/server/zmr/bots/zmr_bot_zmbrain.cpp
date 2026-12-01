#include "cbase.h"

#include "npcr/npcr_senses.h"

#include "npcs/zmr_playerbot.h"
#include "npcs/zmr_zombiebase.h"
#include "npcs/zmr_zombiebase_shared.h"
#include "zmr_entities.h"
#include "zmr_player.h"

#include "zmr_bot_cvars.h"
#include "zmr_bot_zmbrain.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

CZMBotZMBrain g_ZMBotZMBrain;

CZMBotZMBrain::CZMBotZMBrain()
{
    Reset();
}

void CZMBotZMBrain::Reset()
{
    m_flNextThink = 0.0f;
    m_flNextWave = 0.0f;
    m_flNextCommand = 0.0f;
    m_flNextTrap = 0.0f;
    m_hVictim.Set( nullptr );
}

CZMPlayer* CZMBotZMBrain::FindBotZM() const
{
    for ( int i = 1; i <= gpGlobals->maxClients; i++ )
    {
        CZMPlayer* pPlayer = ToZMPlayer( UTIL_PlayerByIndex( i ) );
        if ( pPlayer && pPlayer->IsBot() && pPlayer->IsZM() && dynamic_cast<CZMPlayerBot*>( pPlayer ) )
            return pPlayer;
    }

    return nullptr;
}

void CZMBotZMBrain::Update()
{
    if ( !zm_bot_allow_zm.GetBool() )
        return;

    if ( gpGlobals->curtime < m_flNextThink )
        return;

    // Better ZMs react faster.
    m_flNextThink = gpGlobals->curtime + ZMBots::DifficultyLerp( 1.5f, 0.5f );

    CZMPlayer* pZM = FindBotZM();
    if ( !pZM )
        return;

    Think( pZM );
}

void CZMBotZMBrain::Think( CZMPlayer* pZM )
{
    CUtlVector<CBasePlayer*> survivors;
    for ( int i = 1; i <= gpGlobals->maxClients; i++ )
    {
        CZMPlayer* pPlayer = ToZMPlayer( UTIL_PlayerByIndex( i ) );
        if ( pPlayer && pPlayer->IsHuman() && pPlayer->IsAlive() )
            survivors.AddToTail( pPlayer );
    }

    if ( survivors.Count() == 0 )
        return;

    CBasePlayer* pVictim = PickVictim( survivors );
    if ( pVictim != m_hVictim.Get() && ZMBots::IsDebugging() )
        Msg( "[ZMBot ZM] New victim: %s\n", pVictim ? pVictim->GetPlayerName() : "<none>" );
    m_hVictim.Set( pVictim );

    if ( !pVictim )
        return;

    if ( gpGlobals->curtime >= m_flNextWave )
        SpawnWave( pZM, survivors, pVictim );

    if ( gpGlobals->curtime >= m_flNextCommand )
        CommandZombies( pZM, pVictim );

    if ( gpGlobals->curtime >= m_flNextTrap )
        UseTraps( pZM, survivors );
}

CBasePlayer* CZMBotZMBrain::PickVictim( const CUtlVector<CBasePlayer*>& survivors ) const
{
    CBasePlayer* pBest = nullptr;
    float flBestScore = -FLT_MAX;

    FOR_EACH_VEC( survivors, i )
    {
        CBasePlayer* pPlayer = survivors[i];

        // Alone = easy prey.
        float flIsolation = 1500.0f;
        FOR_EACH_VEC( survivors, k )
        {
            if ( k != i )
                flIsolation = MIN( flIsolation, pPlayer->GetAbsOrigin().DistTo( survivors[k]->GetAbsOrigin() ) );
        }

        float flHurt = 1.0f - ( pPlayer->GetHealth() / (float)MAX( 1, pPlayer->GetMaxHealth() ) );

        float score = flIsolation + flHurt * 800.0f;

        // Don't flip between victims all the time.
        if ( pPlayer == m_hVictim.Get() )
            score += 300.0f;

        if ( score > flBestScore )
        {
            flBestScore = score;
            pBest = pPlayer;
        }
    }

    return pBest;
}

ZombieClass_t CZMBotZMBrain::PickClass( CZMPlayer* pZM, const CUtlVector<CBasePlayer*>& survivors, int budget ) const
{
    // Are the survivors bunched up or spread out?
    bool bGrouped = false;
    float flMaxSpread = 0.0f;
    FOR_EACH_VEC( survivors, i )
    {
        int nNear = 0;
        FOR_EACH_VEC( survivors, k )
        {
            if ( k == i )
                continue;

            float dist = survivors[i]->GetAbsOrigin().DistTo( survivors[k]->GetAbsOrigin() );
            flMaxSpread = MAX( flMaxSpread, dist );
            if ( dist < 300.0f )
                ++nNear;
        }

        if ( nNear >= 2 )
            bGrouped = true;
    }

    struct Choice_t
    {
        ZombieClass_t zclass;
        float weight;
    };

    Choice_t choices[] = {
        { ZMCLASS_SHAMBLER, 60.0f },
        { ZMCLASS_DRIFTER, 15.0f },
        { ZMCLASS_BANSHEE, flMaxSpread > 600.0f ? 15.0f : 8.0f },                                  // Fast flankers for stragglers.
        { ZMCLASS_HULK, bGrouped ? 12.0f : 4.0f },                                                 // Tanks for groups.
        { ZMCLASS_IMMOLATOR, ( bGrouped && ZMBots::GetDifficulty() >= 2 ) ? 6.0f : 0.0f },         // Expensive, only for good ZMs.
    };

    float total = 0.0f;
    for ( auto& c : choices )
    {
        if ( CZMBaseZombie::GetCost( c.zclass ) > budget || !CZMBaseZombie::HasEnoughPopToSpawn( c.zclass ) )
            c.weight = 0.0f;
        total += c.weight;
    }

    if ( total <= 0.0f )
        return ZMCLASS_INVALID;

    float pick = random->RandomFloat( 0.0f, total );
    for ( auto& c : choices )
    {
        if ( pick < c.weight )
            return c.zclass;
        pick -= c.weight;
    }

    return ZMCLASS_SHAMBLER;
}

CZMEntZombieSpawn* CZMBotZMBrain::PickSpawner( const CUtlVector<CBasePlayer*>& survivors, const Vector& vecVictim, ZombieClass_t zclass ) const
{
    CZMEntZombieSpawn* pBest = nullptr;
    float flBestScore = FLT_MAX;

    CBaseEntity* pEnt = nullptr;
    while ( ( pEnt = gEntList.FindEntityByClassname( pEnt, "info_zombiespawn" ) ) != nullptr )
    {
        auto* pSpawn = dynamic_cast<CZMEntZombieSpawn*>( pEnt );
        if ( !pSpawn || !pSpawn->IsActive() || !pSpawn->CanSpawn( zclass ) )
            continue;

        const Vector vecPos = pSpawn->WorldSpaceCenter();
        float flDist = vecPos.DistTo( vecVictim );

        // Close to the victim, but not on top of them.
        float score = flDist;
        if ( flDist < 400.0f )
            score += 1500.0f;

        // Out of sight is much better. Zombies popping up in front of you is no fun.
        FOR_EACH_VEC( survivors, i )
        {
            if ( survivors[i]->GetAbsOrigin().DistToSqr( vecPos ) > ( 2000.0f * 2000.0f ) )
                continue;

            trace_t tr;
            UTIL_TraceLine( survivors[i]->EyePosition(), vecPos + Vector( 0, 0, 16 ), MASK_BLOCKLOS, survivors[i], COLLISION_GROUP_NONE, &tr );
            if ( tr.fraction >= 0.98f )
            {
                score += 5000.0f;
                break;
            }
        }

        if ( score < flBestScore )
        {
            flBestScore = score;
            pBest = pSpawn;
        }
    }

    return pBest;
}

void CZMBotZMBrain::SpawnWave( CZMPlayer* pZM, const CUtlVector<CBasePlayer*>& survivors, CBasePlayer* pVictim )
{
    // Enough of them already walking around?
    int nAlive = 0;
    g_ZombieManager.ForEachAliveZombie( [&nAlive]( CZMBaseZombie* pZombie )
        {
            ++nAlive;
        } );

    int nMaxAlive = (int)ZMBots::DifficultyLerp( 8.0f, 25.0f ) + 2 * survivors.Count();
    if ( nAlive >= nMaxAlive )
    {
        m_flNextWave = gpGlobals->curtime + 5.0f;
        return;
    }

    // Save up for a proper wave instead of trickling zombies in one by one.
    const int nCheapest = CZMBaseZombie::GetCost( ZMCLASS_SHAMBLER );
    int nWaveBudget = (int)( nCheapest * ZMBots::DifficultyLerp( 4.0f, 10.0f ) * ( 1.0f + 0.25f * ( survivors.Count() - 1 ) ) );
    int nRes = pZM->GetResources();

    if ( nRes < nWaveBudget )
    {
        m_flNextWave = gpGlobals->curtime + 2.0f;
        return;
    }

    // Spend it all, a little extra when rich.
    int nBudget = nRes;
    int nPlanned = 0;
    int nQueued = 0;
    CZMEntZombieSpawn* pLastSpawn = nullptr;

    for ( int i = 0; i < 20 && ( nAlive + nQueued ) < nMaxAlive; i++ )
    {
        ZombieClass_t zclass = PickClass( pZM, survivors, nBudget - nPlanned );
        if ( zclass == ZMCLASS_INVALID )
            break;

        CZMEntZombieSpawn* pSpawn = PickSpawner( survivors, pVictim->GetAbsOrigin(), zclass );
        if ( !pSpawn && zclass != ZMCLASS_SHAMBLER )
        {
            // This class isn't allowed anywhere nearby, fall back to the basics.
            zclass = ZMCLASS_SHAMBLER;
            if ( CZMBaseZombie::GetCost( zclass ) > nBudget - nPlanned )
                break;
            pSpawn = PickSpawner( survivors, pVictim->GetAbsOrigin(), zclass );
        }

        if ( !pSpawn )
            break;

        if ( !pSpawn->QueueUnit( pZM, zclass, 1 ) )
            break;

        nPlanned += CZMBaseZombie::GetCost( zclass );
        ++nQueued;
        pLastSpawn = pSpawn;
    }

    if ( nQueued > 0 )
    {
        // Better ZMs send waves more often.
        m_flNextWave = gpGlobals->curtime + ZMBots::DifficultyLerp( 30.0f, 12.0f );

        if ( ZMBots::IsDebugging() )
        {
            Msg( "[ZMBot ZM] Wave: %i zombies (%i res of %i) at spawner #%i towards %s\n",
                nQueued, nPlanned, nRes, pLastSpawn ? pLastSpawn->entindex() : -1, pVictim->GetPlayerName() );
        }
    }
    else
    {
        m_flNextWave = gpGlobals->curtime + 5.0f;
    }
}

void CZMBotZMBrain::CommandZombies( CZMPlayer* pZM, CBasePlayer* pVictim )
{
    m_flNextCommand = gpGlobals->curtime + 3.0f;

    const Vector vecVictim = pVictim->GetAbsOrigin();
    int nCommanded = 0;

    g_ZombieManager.ForEachAliveZombie( [&]( CZMBaseZombie* pZombie )
        {
            if ( nCommanded >= 30 )
                return;

            // Already close.
            if ( pZombie->GetAbsOrigin().DistToSqr( vecVictim ) < ( 250.0f * 250.0f ) )
                return;

            // It's busy with somebody it can see, leave it alone.
            bool bBusy = false;
            NPCR::CBaseSenses* pSenses = pZombie->GetSenses();
            if ( pSenses )
            {
                pSenses->IterateKnown( [&bBusy]( const NPCR::KnownEntity* pKnown )
                    {
                        CBaseEntity* pEnt = pKnown->GetEntity();
                        if ( pEnt && pEnt->IsPlayer() && pEnt->IsAlive() && pKnown->CanSee() )
                        {
                            bBusy = true;
                            return true;
                        }
                        return false;
                    } );
            }

            if ( bBusy )
                return;

            // Spread them out a little around the target.
            Vector vecGoal = vecVictim + Vector( random->RandomFloat( -96.0f, 96.0f ), random->RandomFloat( -96.0f, 96.0f ), 0.0f );
            pZombie->Command( pZM, vecGoal );
            ++nCommanded;
        } );
}

void CZMBotZMBrain::UseTraps( CZMPlayer* pZM, const CUtlVector<CBasePlayer*>& survivors )
{
    m_flNextTrap = gpGlobals->curtime + 1.0f;

    // Worse ZMs forget about their traps.
    if ( random->RandomFloat( 0.0f, 1.0f ) > ZMBots::DifficultyLerp( 0.3f, 1.0f ) )
        return;

    CBaseEntity* pEnt = nullptr;
    while ( ( pEnt = gEntList.FindEntityByClassname( pEnt, "info_manipulate" ) ) != nullptr )
    {
        auto* pTrap = dynamic_cast<CZMEntManipulate*>( pEnt );
        if ( !pTrap || !pTrap->IsActive() )
            continue;

        if ( !pZM->HasEnoughRes( pTrap->GetCost() ) )
            continue;

        const Vector vecTrap = pTrap->GetAbsOrigin();

        FOR_EACH_VEC( survivors, i )
        {
            if ( survivors[i]->GetAbsOrigin().DistToSqr( vecTrap ) > ( 256.0f * 256.0f ) )
                continue;

            if ( ZMBots::IsDebugging() )
                Msg( "[ZMBot ZM] Trap '%s' (#%i, cost %i) on %s\n", pTrap->GetDescription(), pTrap->entindex(), pTrap->GetCost(), survivors[i]->GetPlayerName() );

            pTrap->Trigger( pZM );

            // One at a time.
            m_flNextTrap = gpGlobals->curtime + ZMBots::DifficultyLerp( 15.0f, 5.0f );
            return;
        }
    }
}
