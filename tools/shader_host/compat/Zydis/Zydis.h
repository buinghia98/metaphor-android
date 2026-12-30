// Stand-in for the host build: the arm64 paths of the recompiler name these types through
// common/decoder.h but never use them.
#pragma once
typedef int ZydisDecodedInstruction;
typedef int ZydisDecodedOperand;
typedef int ZydisDecoder;
typedef int ZydisFormatter;
typedef unsigned ZyanStatus;
