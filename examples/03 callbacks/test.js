const addon = require('./build/Release/addon');
const assert = require('node:assert/strict');

addon(msg => {
  assert.equal(msg, 'hello world');
  console.log(msg); // 'hello world'
});

assert.throws(() => addon({}), TypeError);
const original = new Error('callback failed');
assert.throws(() => addon(() => { throw original; }), error => error === original);
