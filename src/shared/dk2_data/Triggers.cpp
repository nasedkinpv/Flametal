#include "dk2_data/Triggers.h"

#include <cstring>

namespace dk2::data {

void TriggerScript::parse(const std::vector<KwdRecord>& records) {
    byId_.clear();
    for (const KwdRecord& r : records) {
        if ((r.tag != 213 && r.tag != 214) || r.bytes.size() < 16) continue;
        TriggerRecord t;
        t.action = r.tag == 214;
        std::memcpy(t.d, r.bytes.data(), 8);
        t.id = le16(r.bytes.data() + 8);
        t.next = le16(r.bytes.data() + 10);
        t.child = le16(r.bytes.data() + 12);
        t.type = r.bytes[14];
        t.repeat = r.bytes[15];
        byId_[t.id] = t;
    }
}

}  // namespace dk2::data
