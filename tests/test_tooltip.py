import shutil
import subprocess
import unittest
from pathlib import Path


class TooltipTest(unittest.TestCase):
    @unittest.skipUnless(shutil.which('node'), 'node is required to exercise the tooltip JavaScript')
    def test_account_lines_and_markup_are_safe(self):
        script = Path(__file__).parent.parent / 'plugin' / 'Tooltip.js'
        check = r'''
const fs = require('fs'), vm = require('vm'), assert = require('assert');
const ctx = {}; vm.createContext(ctx); vm.runInContext(fs.readFileSync(process.argv[1], 'utf8'), ctx);
const lines = ctx.accounts([{username:'user@mail.ru', unread:10}, {username:'<img src=x>\nother', unread:1}, {username:'zero', unread:0}]);
assert.strictEqual(JSON.stringify(lines), JSON.stringify(['user@mail.ru (10)', '‹img src=x› other (1)']));
assert.strictEqual(ctx.text('online', true, lines, 'Есть непрочитанные:', 'unread', 'partial', 'auth', 'error', 'open'), 'Есть непрочитанные:\nuser@mail.ru (10)\n‹img src=x› other (1)');
assert.ok(ctx.text('partial', true, lines, 'header', 'unread', 'partial', 'auth', 'error', 'open').startsWith('partial\nheader\n'));
assert.strictEqual(ctx.accounts(Array(17).fill({})).length, 0);
'''
        subprocess.run(['node', '-e', check, str(script)], check=True)
