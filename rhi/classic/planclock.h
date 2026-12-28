// planclock.h : what the cutaway's own threads take, for the measurements of the console's list ("measure& NAME SECONDS", parts.inl). Every thread adds the time of each piece of its work; each sum has one writer.
#pragma once
#include <atomic>
namespace planclock {
enum Who { kFloors, kPieces, kLinks, kThings, kRooms, kWho };   // floors and hexes round him; the plan of the pieces (ways 1 to 4 and 6); what is connected with what; the plan by things (5, 6); floors of different height indoors
static const char* const kNames[kWho] = { "floors round him", "plan of the pieces", "connections of things", "plan by things", "floors of different height" };
struct Sum { std::atomic<double> ms{ 0 }; std::atomic<unsigned> n{ 0 }; std::atomic<float> most{ 0 }; }; inline Sum sum[kWho];   // most: since whoever measures put it back to 0
inline void Add(Who w, double ms) { Sum& s = sum[w]; s.ms = s.ms + ms; ++s.n; if ((float)ms > s.most) s.most = (float)ms; }
}
