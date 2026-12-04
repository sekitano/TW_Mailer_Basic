#pragma once
#include <string>


void loadBlacklist(const std::string& filePath); // execute once when server starts
bool isBlocked(const std::string& ip);
void registerFailedLogin(const std::string& username, const std::string& ip);
void registerSuccessfulLogin(const std::string& username, const std::string& ip);