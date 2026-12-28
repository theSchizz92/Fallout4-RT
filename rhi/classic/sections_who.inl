// What is to be seen besides the player's surroundings (sections.inl): everybody else in a fight, and the place under the pointer while aiming. After combat.inl.
extern "C++" {
namespace world {
static int Others(float (*out)[3], int most)
{
    int n = 0; if (fight::state != fight::kPeace) for (const turns::Fighter& f : fight::order.all) if (n < most - 1 && !f.out && f.id != 0x14) if (void* a = fight::ActorOf(f.id)) if (!fight::Down(a)) if (const float* p = fight::Place(a)) memcpy(out[n++], p, 12);
    if (n < most && hexmove::aiming && hexmove::hover.node >= 0 && NowMs() - hexmove::hover.at < 700) memcpy(out[n++], hexmove::hover.hit, 12); return n;
}
}
}
