// melonDS's headers with every member in reach. (The standard headers first: they are not to be opened too.)
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <bitset>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <functional>
#include <iostream>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <queue>
#include <set>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <variant>
#include <vector>

#define private public
#define protected public
#include "FIFO.h"
#include "GPU3D.h"
#include "NDS.h"
#include "SPU.h"
#undef private
#undef protected
