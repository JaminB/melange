// Melange 0.20 rules documents and the SHA-256 their resolved form had in 0.20.0 (3725d0d), recorded by running the 0.20
// resolver over the selftest registry (MakeWorld). 0.21 adds teams.ai, sides, max and takeover; every new member is absent
// when unused, so these documents must resolve to exactly the same bytes. Never edit a hash to make the check pass.
struct V020 {
    const char* doc;
    const char* sha256;
};
const V020 kV020[] = {
    {R"({"format":"melange-rules-1","mode":"vanilla/FE.Scheme.Standard"})", "2104f2f5565f1b32f51f948787aca94525b3b87a9cbe06ed34b1b505d3ea90a3"},
    {R"({"format":"melange-rules-1","mode":"vanilla/FE.Scheme.Standard","teams":{"worms":8}})", "79eb737a468fa0deac84bd76ddf3e8424d56318d0ceff904dc85837389391df1"},
    {R"({"format":"melange-rules-1","mode":"vanilla/FE.Scheme.Standard","teams":{"worms":[8,6,0,4],"spawns":"safe"}})", "abcf3f218a94f5447165982a8ac0ba90b25f2ff57ca374e967c351a32d827b3a"},
    {R"({"format":"melange-rules-1","mode":"vanilla/FE.Scheme.Standard","teams":{"worms":8,"spawns":"safe","slots":32}})", "4fa109851c2f112e70a8ee98224daa810de15bac7d9dd91dac352317f29de267"},
    {R"({"format":"melange-rules-1","mode":"vanilla/FE.Scheme.Standard","teams":{"spawns":"engine","slots":16}})", "2104f2f5565f1b32f51f948787aca94525b3b87a9cbe06ed34b1b505d3ea90a3"},
    {R"({"format":"melange-rules-1","mode":"vanilla/FE.Scheme.Standard","teams":{"spawns":"engine","worms":[3,3]}})", "ec63895ab4e40d3aa99ce78c92409220620bdb76619894116867f9090bbf2c58"},
    {R"({"format":"melange-rules-1","mode":"vanilla/FE.Scheme.Standard","teams":{}})", "c1c08210720b98d09cd21b886c6bdb3536e464b4a6e1fa04b3f48e2ab44a0e37"},
    {R"({"format":"melange-rules-1","mode":"vanilla/FE.Scheme.Standard","teams":{"slots":32,"spawns":"engine"}})", "34c76b12766d79543323cd4dd40c04d0b97f785bf887924cedb2af1e37d3dea8"},
    {R"({"format":"melange-rules-1","mode":"scheme/FETXT.Scheme.Kanly","scheme":{"TurnTime":45000},"weapons":{"Bazooka":{"ammo":3}},"teams":{"worms":[7,1,8]}})", "5ae635aa734f1fc31699ff65e1de2ec3878ec023956f1521594bbf5cd8d484d3"},
    {R"({"format":"melange-rules-1","name":"Friday Sandworms","mode":"sandtide/sandworms","scheme":{"TurnTime":30000,"WormHealth":150,"SuddenDeath":1},"weapons":{"*":{"delay":1},"Bazooka":{"ammo":2,"delay":1},"Sheep":{"ammo":0},"HolyHandGrenade":{"ammo":1,"delay":3,"crate":5},"HealthMystery":{"crate":40}},"mods":{"sandtide":{"teamClockMs":120000,"technique":"gnaw"}},"note":"selftest","x-source":"rules_doc_selftest"})", "613dd26a1a0635c71c5b5753cd265923c08417323894dbb2401c0713900a826a"},
    {R"({"format":"melange-rules-1","mode":"sandtide/sandworms","teams":{"worms":8,"slots":32},"mods":{"sandtide":{"teamClockMs":180000}}})", "927e240663f0da3724d171e15d6d683a86dc92805bd15d3a1928891de5aa0df8"},
};
