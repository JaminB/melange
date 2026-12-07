// `node --test tools/playtest/test` (Node 24 does not accept a bare directory): resolves to this index, which loads the suites.
require('./lease.test.mjs');
require('./guards.test.mjs');
require('./doctor.test.mjs');
require('./deploy.test.mjs');
require('./game.test.mjs');
require('./flows.test.mjs');
require('./watchdog-guards.test.mjs');
require('./evidence.test.mjs');
require('./assert.test.mjs');
require('./turns.test.mjs');
require('./sandtide-clock.test.mjs');
require('./peerkill.test.mjs');
require('./mentat.test.mjs');
require('./aitrace.test.mjs');
