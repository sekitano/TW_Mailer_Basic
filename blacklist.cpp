# include "blacklist.h"
#include <mutex>
#include <ctime>
#include <map>
#include <fstream>
#include <iostream>

using namespace std;

static mutex blacklistMutex; // static, shared mutex for all threads
static string blacklistFile;

static map<string,int> failedAttempts; // key is "username@IP"
static map<string,time_t> blockedUntil; // key is IP

// internal helper function
// writes all entries in blockedUntil to the blacklist.txt file
static void saveBlacklist()
{
    // caller function must already use blacklistMutex

    // open blacklist file and rewrite its contents based on the current contents of the blockedUntil Map
    ofstream file(blacklistFile);
    if(!file)
    {
        cerr << "couldn't open the blacklist file" << endl;
        return;
    }

    // write to blacklist file
    for(const auto& [key, value] : blockedUntil)
    {
        file << key << " " << value << endl;
    }
}

/////////////////////////////////////////////////////////////////////////////////////
// all lines in blacklist.txt that have an outstanding date are written in blockedUntil
void loadBlacklist(const string& filePath)
{    
    lock_guard<mutex> lock(blacklistMutex); // automatically releases mutex at end of scope

    blacklistFile = filePath;

    // open blacklist file
    ifstream file(blacklistFile);
    if(!file)
    {
        // not neccessarily an error, if ofstream hasn't created the file yet it can just not exist yet
        return;
    }

    string ip;
    time_t blockTime;
    while (file >> ip >> blockTime)
    {
        if(blockTime > time(nullptr))
        {
            blockedUntil[ip] = blockTime;
        }
    }
}

/////////////////////////////////////////////////////////////////////////////////////

bool isBlocked(const string& ip)
{
    lock_guard<mutex> lock(blacklistMutex); 

    auto entry = blockedUntil.find(ip); 

    // entry isn't in the map
    if(entry == blockedUntil.end())
    {
        return false;
    }
    // the block hasn't expired yet
    if(entry->second > time(nullptr))
    {
        return true;
    }
    // user has already been blocked for 60s, remove the entry
    blockedUntil.erase(ip);
    saveBlacklist();
    return false;
}

/////////////////////////////////////////////////////////////////////////////////////

void registerFailedLogin(const string& username, const string& ip)
{
    lock_guard<mutex> lock(blacklistMutex); 

    string key = username + "@" + ip;
    // register failed login attempt
    failedAttempts[key]++;

    // if there are >=3 failed Login attempts
    // => block the IP and reset the failed attempts for the user in failedAttempts
    int failures = failedAttempts[key];
    if(failures >=3)
    {
        blockedUntil[ip] = time(nullptr) + 60;
        failedAttempts.erase(key);
        saveBlacklist();
    }
}

/////////////////////////////////////////////////////////////////////////////////////

void registerSuccessfulLogin(const string& username, const string& ip)
{
    lock_guard<mutex> lock(blacklistMutex); 

    string key = username + "@" + ip;
    failedAttempts.erase(key);
}