// The public SDK header must stay usable from C++ (extern "C", no C-only syntax).
#include "giii/sdk.h"

extern "C" int giii_app_main(const giii_app_args_t *args)
{
    return args == nullptr ? 1 : 0;
}

int main()
{
    giii_app_args_t args{giii_sdk_runtime_version(), "cxx"};
    return giii_app_main(&args);
}
