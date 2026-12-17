import {ControlDatabase} from '../../src/database.js';
const [directory,approvalId]=process.argv.slice(2);
if(!directory||!approvalId)throw new Error('Missing test arguments');
const db=new ControlDatabase(directory);
db.sql.exec('BEGIN IMMEDIATE');
db.sql.prepare("UPDATE approvals SET document=json_set(document,'$.state','Approved') WHERE id=?").run(approvalId);
process.stdout.write('uncommitted\n');
setInterval(()=>{},1000);
