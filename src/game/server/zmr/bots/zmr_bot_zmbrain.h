#pragma once

#include "zmr_shareddefs.h"

class CZMPlayer;
class CZMEntZombieSpawn;

//
// Plays the Zombie Master when a bot is picked as the ZM. (zm_bot_allow_zm)
//
// Every think:
//  1. Picks a victim: the most isolated / hurt survivor.
//  2. Saves resources for a wave, then queues it at a spawner that is close to the victim
//     but out of the survivors' sight.
//  3. Sends idle zombies (that don't see anybody) towards the victim.
//  4. Springs traps (info_manipulate) when a survivor walks by one.
//
class CZMBotZMBrain
{
public:
    CZMBotZMBrain();

    void Reset();
    void Update();

private:
    CZMPlayer* FindBotZM() const;

    void Think( CZMPlayer* pZM );

    CBasePlayer* PickVictim( const CUtlVector<CBasePlayer*>& survivors ) const;
    CZMEntZombieSpawn* PickSpawner( const CUtlVector<CBasePlayer*>& survivors, const Vector& vecVictim, ZombieClass_t zclass ) const;
    ZombieClass_t PickClass( CZMPlayer* pZM, const CUtlVector<CBasePlayer*>& survivors, int budget ) const;

    void SpawnWave( CZMPlayer* pZM, const CUtlVector<CBasePlayer*>& survivors, CBasePlayer* pVictim );
    void CommandZombies( CZMPlayer* pZM, CBasePlayer* pVictim );
    void UseTraps( CZMPlayer* pZM, const CUtlVector<CBasePlayer*>& survivors );

    float m_flNextThink;
    float m_flNextWave;
    float m_flNextCommand;
    float m_flNextTrap;

    CHandle<CBasePlayer> m_hVictim;
};

extern CZMBotZMBrain g_ZMBotZMBrain;
