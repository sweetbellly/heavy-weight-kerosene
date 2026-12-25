// Every bite: a change in the game's fitness script (000069, 1.0.2.1), func_012a70, where an item's effects are given to a character. Written anew,
// shorter, with the food of each bite added to a number of ours and, 8 bytes on, the object of the character who gets it (the address goes in at
// kEatNumber, stored as the script's operands are).
constexpr uint32_t kEatAt = 0x12B15, kEatNumber = 20;
constexpr uint64_t kEatTheirs = 0x0939D17F3C6BF906ull;  // the hash (FNV-1a) of what stands there
const uint8_t kEatOurs[] = {
    62,93,79,4,100,17,246,194,203,83,244,29,69,76,194,148,167,182,112,203,45,103,153,63,21,207,137,71,161,96,86,59,164,235,173,208,67,17,105,49,
    149,17,105,184,162,184,101,161,96,109,125,25,183,12,44,158,18,86,59,183,140,25,183,208,67,17,105,104,64,17,197,51,199,62,93,79,4,100,17,246,
    194,245,91,58,186,69,76,213,148,167,182,86,59,208,67,221,11,104,64,170,197,51,244,62,93,79,4,100,17,246,194,252,47,224,59,69,76,3,148,167,
    182,86,59,208,67,104,64,79,197,51,17,31,10,79,148,4,100,17,246,194,177,199,202,12,69,76,3,148,167,182,86,59,208,67,104,64,79,197,51,186,};
