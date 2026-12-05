#include <iostream>
#include <string>
#include <filesystem>
#include <fstream>
#include <cstdlib>
#include <cerrno>
#include <thread>
#include <mutex>
#include <system_error>
#include <utility>

#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>

#include "ldap_auth.h"
#include "blacklist.h"

using namespace std;
namespace fs = std::filesystem;

mutex mailSpoolMutex; // schützt bei gemeinsamen mail spool zugriff
mutex logMutex; // schützt beim konsolen output

struct Session
{
    string username;
    string clientIP;
    bool loggedIn = false;
};

struct ClientConnection
{
    int socket;
    string receiveBuffer;
    Session session;
};

bool readLine(ClientConnection& client, string& line);
bool sendAll(int clientSocket, const string& data);
bool sendResponse(int clientSocket, const string& response);
bool isValidUsername(const string& username);

bool handleLogin(ClientConnection& client);
bool handleSend(ClientConnection& client, const string& spoolDirectory);
bool handleList(ClientConnection& client, const string& spoolDirectory);
bool handleRead(ClientConnection& client, const string& spoolDirectory);
bool handleDelete(ClientConnection& client, const string& spoolDirectory);

void handleClient(ClientConnection client, const string& spoolDirectory);

int main (int argc, char* argv[])
{

    if (argc != 3) 
    {
        lock_guard<mutex> lock(logMutex);
        cerr << "Usage: ./server <port> <mail-spool-directoryname>" << endl;
        return 1;
    }

    int port = atoi(argv[1]);
    string spoolDirectory = argv[2];

    if (port < 1 || port > 65535)
    {
        lock_guard<mutex> lock(logMutex);
        cerr << "Invalid port number!" << endl;
        return 1;
    }

    try 
    {
        fs::create_directories(spoolDirectory);
    }
    catch (const fs::filesystem_error& e)
    {
        lock_guard<mutex> lock(logMutex);
        cerr << "Cannot create mail spool directory: " << e.what() << endl;
        return 1;
    }
    // nachdem das spool directory erstellt ist, den blacklist file einlesen falls er schon existiert
    loadBlacklist((fs::path(spoolDirectory) / "blacklist.txt").string());

    int serverSocket = socket(AF_INET, SOCK_STREAM, 0); // IPv4, TCP, passendes Protokoll von Betriebssystem gewählt

    if (serverSocket == -1)
    {
        lock_guard<mutex> lock(logMutex);
        cerr << "Error creating Socket!" << endl;
        return 1;
    }

    int opt = 1;
    // socket einstellungen werden festgelegt
    // params: für welchen socket, welche einstellung verändern (allgemeine), welche einstellung, 1, größe in bytes
    if (setsockopt(serverSocket, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt)) == -1) // ??????
    {
        lock_guard<mutex> lock(logMutex);
        cerr << "Error setting socket options!" << endl;
        close(serverSocket);
        return 1;
    }

    sockaddr_in serverAddress{}; // erstellt sturktur für IPv4 addressen -> mit nullwerten initialisiert

    serverAddress.sin_family = AF_INET; // festgelegt dass IPv4 verwendet wird
    serverAddress.sin_addr.s_addr = INADDR_ANY; // -> hört auf alle verfügbare IPv4 schnittstelle ab
    serverAddress.sin_port = htons(port); // port wird festgelegt  ---  htons = host to network short, wandelt portnumber in richtige byte reihenfolgen für netzwerk um

    if (bind(serverSocket, (sockaddr*)&serverAddress, sizeof(serverAddress)) == -1) // socket an port binden, params: socket von server, netzwerkaddresse, größe der addressstruktur
    {
        lock_guard<mutex> lock(logMutex);
        cerr << "Error binding socket to port " << port << endl;
        close(serverSocket);
        return 1;
    }

    if (listen(serverSocket, 5) == -1) // listen mode sozusagen, warten auf connection requests, 5 == warteschlange für not accepted connections
    {
        lock_guard<mutex> lock(logMutex);
        cerr << "Error listening on socket!" << endl;
        close(serverSocket);
        return 1;
    }

    {
        lock_guard<mutex> lock(logMutex);
        cout << "TW-Mailer Server started on port " << port << endl; // wenn connection erfolgreich ist wird das geprintet
        cout << "Waiting for client..." << endl;
    }
    
    while (true) // server läuft
    {
        sockaddr_in clientAddress{};
        socklen_t clientAddressLength = sizeof(clientAddress);

        int clientSocket = accept(serverSocket, (sockaddr*)&clientAddress, &clientAddressLength); // client verbindung wird angenommen

        if (clientSocket == -1)
        {
            lock_guard<mutex> lock(logMutex);
            cerr << "Error accepting client connection!" << endl;
            continue;
        }

        char clientIP[INET_ADDRSTRLEN];

        inet_ntop(AF_INET, &clientAddress.sin_addr, clientIP, sizeof(clientIP)); // IP Address von client wird in Zeichenkette umgewandelt

        ClientConnection client{clientSocket, "", Session{}}; // erstellen ClientConnection var, clientSocket -> socket vom verbundenen client, "" -> leerer empfangsbuffer, Session starten
        
        client.session.clientIP = clientIP;

        {
            lock_guard<mutex> lock(logMutex);
            cout << "Client connected: " << clientIP << endl;
        }

        try
        {
            thread clientThread(handleClient, std::move(client), spoolDirectory); // für jeden Client eigenen thread starten

            clientThread.detach(); // thread läuft unabhängig weiter
        }
        catch(const system_error& e)
        {
            lock_guard<mutex> lock(logMutex);

            cerr << "Error creating client thread: " << e.what() << endl;

            close(clientSocket);
        }

    }

    close(serverSocket);

    return 0;
}

void handleClient(ClientConnection client, const string& spoolDirectory)
{
    while (true)
    {
        string command;

        if (!readLine(client, command))
        {
            lock_guard<mutex> lock(logMutex);
            cout << "Client closed connection or receiving failed." << endl;
            break;
        }

        {
            lock_guard<mutex> lock(logMutex);
            cout << "Received command: " << command << endl;
        }
        
        if(command != "LOGIN" && command != "QUIT" && !client.session.loggedIn)
        {
            {
                lock_guard<mutex> lock(logMutex);
                cerr << "Error executing command: User not logged in!" << endl;
            }

            sendResponse(client.socket, "ERR\n");
            break;
        }

        if (command == "SEND")
        {
            if (!handleSend(client, spoolDirectory))
            {
                lock_guard<mutex> lock(logMutex);
                cerr << "Error handling SEND command!" << endl;
                break;
            }
        }

        else if (command == "LIST")
        {
            if (!handleList(client, spoolDirectory))
            {
                lock_guard<mutex> lock(logMutex);
                cerr << "Error handling LIST command!" << endl;
                break;
            }
        }

        else if (command == "READ")
        {
            if (!handleRead(client, spoolDirectory))
            {
                lock_guard<mutex> lock(logMutex);
                cerr << "Error handling READ command!" << endl;
                break;
            }
        }

        else if (command == "DEL")
        {
            if (!handleDelete(client, spoolDirectory))
            {
                lock_guard<mutex> lock(logMutex);
                cerr << "Error handling DEL command!" << endl;
                break;
            }
        }

        else if (command == "LOGIN")
        {
            if(!handleLogin(client))
            {
                lock_guard<mutex> lock(logMutex);
                cerr << "Error handling LOGIN command!" << endl;
                break;
            }
        }

        else if (command == "QUIT")
        {
            lock_guard<mutex> lock(logMutex);
            cout << "Client requested to quit." << endl;
            break;
        }
        else
        {
            {
                lock_guard<mutex> lock(logMutex);
                cerr << "Unknown command: " << command << endl;
            }
            

            if (!sendResponse(client.socket, "ERR\n"))
            {
                lock_guard<mutex> lock(logMutex);
                cerr << "Error sending response!" << endl;
                break;
            }
        }
    }

    close(client.socket);

    {
        lock_guard<mutex> lock(logMutex);
        cout << "Client disconnected." << endl;
    }
}

bool sendAll(int clientSocket, const string& data)
{
    size_t totalSent = 0; // hier wird anzahl an erfolgreich gesendeter bytes gespeichert

    while (totalSent < data.size()) // läuft bis alle daten gesendet wurden
    {
        // params: client an dem gesendet wird, wo die noch nicht gesendeten daten beginnen, wie viele bytes noch gesendet werden sollen,
        // MSG_NOSIGNAL: verhindert SIGPIPE signal bei geschlossener verbindung
        ssize_t bytesSent = send(clientSocket, data.data() + totalSent, data.size() - totalSent, MSG_NOSIGNAL); 

        if (bytesSent > 0)
        {
            totalSent += bytesSent;
        }
        else if (bytesSent == -1 && errno == EINTR) // falls systemaufruf durch signal unterbrochen wird, schleife neu durchlaufen
        {
            continue;
        }
        else
        {
            return false;
        }
    }

    return true;
}

bool sendResponse(int clientSocket, const string& response)
{
    return sendAll(clientSocket, response);
}

bool readLine(ClientConnection& client, string& line)
{
    while (true) // läuft bis leere zeile, connection stopped oder error
    {
        size_t position = client.receiveBuffer.find('\n'); // parsen von \n

        if (position != string::npos)
        {
            line = client.receiveBuffer.substr(0, position); // line ohne \n hier rein

            client.receiveBuffer.erase(0, position + 1); // daten aus buffer raus

            if (!line.empty() && line.back() == '\r') // windows zeilenumbrüche berücksichtigt
             {
                line.pop_back();
             }

             return true;
        }

        char buffer[1024]; // empfangene daten zuerst hier reingespeichert

        // params: client von dem empfangen wird, speicherort der daten, max. größe pro empfang, 0 == keine speziellen flags setzen
        ssize_t bytesReceived = recv(client.socket, buffer, sizeof(buffer), 0); // daten empfangen

        if (bytesReceived > 0)
         {
            client.receiveBuffer.append(buffer, bytesReceived);
         }
         else if (bytesReceived == 0)
         {
            return false;
         }
         else 
         {
            if (errno == EINTR) 
            {
                continue;
            }

            return false;
         }
    }
}

bool isValidUsername(const string& username)
{
    if (username.empty() || username.length() > 8)
    {
        return false;
    }

    for (char c : username)
    {
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')))
        {
            return false;
        }
    }

    return true;
}

bool handleLogin(ClientConnection& client)
{
    // Username und Password holen
    string username; 
    string password;
    if (!readLine(client, username))
    {
        return false;
    }
    if (!readLine(client, password))
    {
        return false;
    }

    if(client.session.loggedIn)
    {
        {
            lock_guard<mutex> lock(logMutex);
            cerr << "Error using LOGIN command, User already logged in!" << endl;
        }

        return sendResponse(client.socket, "ERR\n");
    }

    // Check ob die IP schon gesperrt ist
    if(isBlocked(client.session.clientIP))
    {
        return sendResponse(client.socket, "ERR\n");
    }

    // Prüfen ob der Username gültig ist
    if (!isValidUsername(username))
    {
        {
            lock_guard<mutex> lock(logMutex);
            cerr << "Invalid Username." << endl;
        }
        
        registerFailedLogin(username, client.session.clientIP);
        return sendResponse(client.socket, "ERR\n");
    }

    // LDAP Abfrage
    if(!ldapAuthenticate(username, password))
    {
        {
            lock_guard<mutex> lock(logMutex);
            cerr << "LDAP login failed." << endl;
        }

        registerFailedLogin(username, client.session.clientIP);
        return sendResponse(client.socket, "ERR\n");
    }

    {
        lock_guard<mutex> lock(logMutex);
        cout << "LDAP login successful!" << endl;
    }

    // erfolg:
    registerSuccessfulLogin(username, client.session.clientIP);
    // session informationen updaten
    client.session.loggedIn = true;
    client.session.username = username;

    return sendResponse(client.socket, "OK\n");
}


bool handleSend(ClientConnection& client, const string& spoolDirectory)
{
    string sender = client.session.username;
    string receiver;
    string subject;
    string message;
    string line;


    if (!readLine(client, receiver)) 
    {
        return false;
    }
    if (!readLine(client, subject)) 
    {
        return false;
    }

    while (true)
    {
        if (!readLine(client, line)) 
        {
            return false;
        }

        if (line == ".") 
        {
            break;
        }

        message += line + "\n";
    }

    if (!isValidUsername(receiver) || subject.empty() || subject.length() > 80)
    {
        return sendResponse(client.socket, "ERR\n");
    }
    
    bool success = true;
    string errorMessage;

    {
        lock_guard<mutex> lock(mailSpoolMutex);

        fs::path userDirectory = fs::path(spoolDirectory) / receiver;

        try
        {
            fs::create_directories(userDirectory);
        }
        catch (const fs::filesystem_error& e)
        {
            success = false;
            errorMessage = e.what();
        }

        if (success)
        {
            size_t messageNumber = 1;

            while (fs::exists(userDirectory / (to_string(messageNumber) + ".txt")))
            {
                messageNumber++;
            }

            fs::path messageFile = userDirectory / (to_string(messageNumber) + ".txt");

            ofstream file(messageFile);

            if (!file)
            {
                success = false;
                errorMessage = "Error creating message file!";
            }

            else
            {
                file << "Sender: " << sender << "\n";
                file << "Receiver: " << receiver << "\n";
                file << "Subject: " << subject << "\n";
                file << message;

                file.close();

                if (!file)
                {
                    success = false;
                    errorMessage = "Error writing message file!";
                    fs::remove(messageFile);
                }
            }
        } 
    }

    if (!success)
    {
        {
            lock_guard<mutex> lock(logMutex);
            cerr << errorMessage << endl;
        }

        return sendResponse(client.socket, "ERR\n");
    }

    return sendResponse(client.socket, "OK\n");
}

bool handleList(ClientConnection& client, const string& spoolDirectory)
{
    string username = client.session.username;


    if (!isValidUsername(username))
    {
        return sendResponse(client.socket, "0\n");
    }

    fs::path userDirectory = fs::path(spoolDirectory) / username;

    string response;
    size_t messageCount = 0;

    bool readError = false;
    {
        lock_guard<mutex> lock(mailSpoolMutex);

        if (fs::exists(userDirectory))
        {

            while (true)
            {
                fs::path messageFile = userDirectory / (to_string(messageCount + 1) + ".txt");

                if (!fs::exists(messageFile))
                {
                    break;
                }

                ifstream file(messageFile);

                if (!file)
                {
                    readError = true;
                    break;
                }

                string sender;
                string receiver;
                string subject;

                getline(file, sender);
                getline(file, receiver);
                getline(file, subject);

                response += subject + "\n";
                messageCount++;
            }
        } 
    }

    if (readError) 
    {
        sendResponse(client.socket, "ERR\n");
        return false;
    }
    
    string countResponse = to_string(messageCount) + "\n";

    return sendResponse(client.socket, countResponse + response);
}

bool handleRead(ClientConnection& client, const string& spoolDirectory)
{
    string username = client.session.username;
    string numberLine;

    if (!readLine(client, numberLine))
    {
        return false;
    }

    if (numberLine.empty())
    {
        return sendResponse(client.socket, "ERR\n");
    }

    for (char c : numberLine)
    {
        if (c < '0' || c > '9')
        {
            return sendResponse(client.socket, "ERR\n");
        }
    }

    size_t messageNumber;

    try
    {
        messageNumber = stoull(numberLine);
    }
    catch (const exception&)
    {
        return sendResponse(client.socket, "ERR\n");
    }

    if (messageNumber == 0)
    {
        return sendResponse(client.socket, "ERR\n");
    }

    string response = "OK\n";
    
    bool readError = false;

    {
        lock_guard<mutex> lock(mailSpoolMutex);

        fs::path messageFile = fs::path(spoolDirectory) / username / (to_string(messageNumber) + ".txt");

        if (!fs::exists(messageFile))
        {
            readError = true;
        }

        else
        {
            ifstream file(messageFile);

            if (!file)
            {
                readError = true;
            }
            else
            {
                string line;

                while (getline(file, line))
                {
                    response += line + "\n";
                }

                if (file.bad())
                {
                    readError = true;
                }
                else
                {
                    response += ".\n";
                }
            }
        }
    }
    
    if (readError)
    {
        return sendResponse(client.socket, "ERR\n");
    }

    return sendResponse(client.socket, response);
}

bool handleDelete(ClientConnection& client, const string& spoolDirectory)
{
    string username = client.session.username;
    string numberLine;

    if (!readLine(client, numberLine))
    {
        return false;
    }

    if (numberLine.empty())
    {
        return sendResponse(client.socket, "ERR\n");
    }

    for (char c : numberLine)
    {
        if (c < '0' || c > '9')
        {
            return sendResponse(client.socket, "ERR\n");
        }
    }

    size_t messageNumber;

    try
    {
        messageNumber = stoull(numberLine);
    }
    catch (const exception&)
    {
        return sendResponse(client.socket, "ERR\n");
    }

    if (messageNumber == 0)
    {
        return sendResponse(client.socket, "ERR\n");
    }

    bool success = true;
    string errorMessage;

    {
        lock_guard<mutex> lock(mailSpoolMutex);

         fs::path userDirectory = fs::path(spoolDirectory) / username;

        if (!fs::exists(userDirectory))
        {
            success = false;
        }

        if (success)
        {
            fs::path messageFile = userDirectory / (to_string(messageNumber) + ".txt");

            if (!fs::exists(messageFile))
            {
                success = false;
            }

            else
            {
                try
                {
                    size_t messageCount = 0;

                    while (fs::exists(userDirectory / (to_string(messageCount + 1) + ".txt")))
                    {
                        messageCount++;
                    }

                    fs::remove(messageFile);

                    for (size_t i = messageNumber + 1; i <= messageCount; i++)
                    {
                        fs::path oldFile = userDirectory / (to_string(i) + ".txt");

                        fs::path newFile = userDirectory / (to_string(i - 1) + ".txt");

                        fs::rename(oldFile, newFile);
                    }
                }
                catch (const fs::filesystem_error& e)
                {
                    success = false;
                    errorMessage = e.what();
                }
            }         
        }
    }

    if (!success)
    {
        if (!errorMessage.empty())
        {
            lock_guard<mutex> lock(logMutex);
            cerr << "Error deleting message: " << errorMessage << endl;
        }

        return sendResponse(client.socket, "ERR\n");
    }

    return sendResponse(client.socket, "OK\n");
}