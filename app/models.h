// The example app's tables, described once.
#ifndef APP_MODELS_H
#define APP_MODELS_H

#include "laravel_c.h"

#define User_FIELDS(X) \
    X(INT,  id)        \
    X(TEXT, name)      \
    X(TEXT, email)     \
    X(TEXT, password)
MODEL(User, users)

#define Post_FIELDS(X) \
    X(INT,  id)        \
    X(INT,  user_id)   \
    X(TEXT, title)     \
    X(TEXT, body)
MODEL(Post, posts)

#endif
