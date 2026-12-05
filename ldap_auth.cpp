#include "ldap_auth.h"
#include <ldap.h>
#include <iostream>

using namespace std;

// each login builds their own LDAP connection so threads can work without crossing paths

bool ldapAuthenticate(const string& username, const string& password)
{
    const char *ldapUri = "ldap://ldap.technikum-wien.at:389";
    const int ldapVersion = LDAP_VERSION3;

    // password already checked before handing it to ldap, but safety check anyways to prevent anonymous login
    if(password.empty()) 
    {
        // cerr << "password can't be empty" << endl;
        return false;
    }

    int rc = 0; // return code

    /////////////////////////////////////////////////////////////////////////////////////
    // set up LDAP connection
    LDAP* ldapHandle;
    rc = ldap_initialize(&ldapHandle, ldapUri);
    if(rc != LDAP_SUCCESS)
    {
        // cerr << "ldap_init failed" << endl;
        return false;
    }

    /////////////////////////////////////////////////////////////////////////////////////
    // set LDAP version 
    rc = ldap_set_option(ldapHandle, LDAP_OPT_PROTOCOL_VERSION, &ldapVersion);
    if(rc != LDAP_OPT_SUCCESS)
    {
        // cerr << "failed to set LDAP version: " << ldap_err2string(rc) << endl;
        ldap_unbind_ext_s(ldapHandle, NULL, NULL);
        return false;
    }

    /////////////////////////////////////////////////////////////////////////////////////
    // start secure connection (so PW will be safely transferred)
    rc = ldap_start_tls_s(ldapHandle, NULL, NULL);
    if(rc != LDAP_SUCCESS)
    {
        // cerr << "ldap_start_tls_s: " << ldap_err2string(rc) << endl;
        ldap_unbind_ext_s(ldapHandle, NULL, NULL);
        return false;
    }

    /////////////////////////////////////////////////////////////////////////////////////
    // build DN
    string dn = "uid=" + username +",ou=people,dc=technikum-wien,dc=at";
    
    /////////////////////////////////////////////////////////////////////////////////////
    // bind credentials (login)
    BerValue bindCredentials;
    bindCredentials.bv_val = const_cast<char*>(password.c_str());
    bindCredentials.bv_len = password.size();

    rc = ldap_sasl_bind_s(ldapHandle, dn.c_str(), LDAP_SASL_SIMPLE, &bindCredentials, NULL, NULL, NULL);
    if(rc != LDAP_SUCCESS)
    {
        // cerr << "LDAP bind error: " << ldap_err2string(rc) << endl;
        ldap_unbind_ext_s(ldapHandle, NULL, NULL);
        return false;
    }

    /////////////////////////////////////////////////////////////////////////////////////
    // clean up
    // cout << "LDAP login successful" << endl;
    ldap_unbind_ext_s(ldapHandle, NULL, NULL);

    return true;
}