#pragma once
// Where the storefront lives, the one address this lamp trusts with its store:
// http or https, with or without a path. A placeholder until the owner picks
// the address; override it with -DSTORE_URL=\"https://...\". StorePage.py reads
// it from here for the page.

#ifndef STORE_URL
#define STORE_URL "https://ruvl.github.io/SmartLamp/"
#endif
