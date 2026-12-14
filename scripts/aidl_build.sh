#!/bin/bash
# Build the aidl compiler of the Android 17 release from source (host program).
#
# The aidl in the Trusty tree (prebuilts/build-tools, snapshot of 2026-08-28) is newer than the
# release: its C++ output sets TransactionCodeData::schemas, which the binder of the release
# (frameworks/native at android-17.0.0_r2) does not have, and Trusty's AIDL users fail to
# compile. An Android tree builds Trusty with the aidl it builds itself (trusty/user/base/make/
# aidl.mk prefers $ANDROID_BUILD_TOP/out/host/linux-x86/bin/aidl); this does the same with the
# clang and libc++ of the Trusty tree (the host's g++ 13 does not take this code): system/tools/aidl, system/libbase and external/fmtlib of the Trusty tree, and
# liblog (system/logging, src/a17, scripts/keymint_hal_fetch.sh).
#
# Usage: scripts/aidl_build.sh   -> build/aidl/aidl
# scripts/trusty_build.sh and scripts/keymint_hal_build.sh use it when it is there.
set -euo pipefail
ROOT=$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/.." && pwd)
TT=$ROOT/src/trusty
AIDL=$TT/system/tools/aidl
LIBBASE=$TT/system/libbase
LIBLOG=$ROOT/src/a17/system/logging/liblog
FMT=$TT/external/fmtlib
CUTILS=$ROOT/src/a17/system/core/libcutils/include
CLANG=$TT/prebuilts/clang/host/linux-x86/clang-r596125
GTEST=$TT/external/googletest/googletest/include
OUT=$ROOT/build/aidl
for d in $AIDL/main.cpp $CUTILS/cutils/list.h $LIBBASE/logging.cpp $LIBLOG/logger_write.cpp $FMT/include/fmt/format.h $GTEST/gtest/gtest_prod.h; do
  [ -e $d ] || { echo "missing $d (scripts/trusty_fetch.sh, scripts/keymint_hal_fetch.sh)" >&2; exit 1; }
done
rm -rf $OUT/obj
mkdir -p $OUT/obj $OUT/gen
# parser and lexer, as Soong generates them (yacc with location.hh and position.hh)
bison -Wno-deprecated -d -o $OUT/gen/aidl_language_y.cpp --defines=$OUT/gen/aidl_language_y.h $AIDL/aidl_language_y.yy
flex -o $OUT/gen/aidl_language_l.cpp $AIDL/aidl_language_l.ll
INC="-I$AIDL -I$AIDL/include -I$CUTILS -I$OUT/gen -I$LIBBASE/include -I$LIBLOG/include -I$FMT/include -I$GTEST"
CXX="$CLANG/bin/clang++ -stdlib=libc++ -std=gnu++2b -O1 -w -DFMT_HEADER_ONLY -DPLATFORM_SDK_VERSION=37 -D_FILE_OFFSET_BITS=64"
SRCS=$(cd $AIDL && sed -n '/name: "libaidl-common"/,/^}/p' Android.bp | grep -o '"[a-z_]*\.cpp"' | tr -d '"')
objs=() pids=()
for f in $SRCS main.cpp; do objs+=($OUT/obj/aidl_${f%.cpp}.o); $CXX $INC -c $AIDL/$f -o ${objs[-1]} & pids+=($!); done
for f in aidl_language_y aidl_language_l; do objs+=($OUT/obj/$f.o); $CXX $INC -c $OUT/gen/$f.cpp -o ${objs[-1]} & pids+=($!); done
for f in chrono_utils cmsg file hex logging mapped_file parsebool parsenetaddress posix_strerror_r process \
         properties result stringprintf strings threads test_utils errors_unix; do
  objs+=($OUT/obj/base_$f.o); $CXX $INC -c $LIBBASE/$f.cpp -o ${objs[-1]} & pids+=($!)
done
for f in log_event_list log_event_write logger_name logger_read logger_write logprint properties; do
  objs+=($OUT/obj/log_$f.o); $CXX $INC -DLIBLOG_LOG_TAG=1006 -DSNET_EVENT_LOG_TAG=1397638484 \
    -c $LIBLOG/$f.cpp -o ${objs[-1]} & pids+=($!)
done
# libgtest: aidl_checkapi.cpp prints values with gtest's printers (static_libs of aidl_defaults)
objs+=($OUT/obj/gtest_all.o); $CXX $INC -I$GTEST/.. -c $GTEST/../src/gtest-all.cc -o ${objs[-1]} & pids+=($!)
fail=0
for p in "${pids[@]}"; do wait $p || fail=1; done
[ $fail = 0 ] || { echo "aidl: compile errors" >&2; exit 1; }
$CLANG/bin/clang++ -stdlib=libc++ -static-libstdc++ -fuse-ld=lld -o $OUT/aidl "${objs[@]}" \
  -L$CLANG/lib/x86_64-unknown-linux-gnu -Wl,-Bstatic -lc++ -lc++abi -Wl,-Bdynamic -lpthread
$OUT/aidl --help 2>&1 | head -1
ls -la $OUT/aidl
