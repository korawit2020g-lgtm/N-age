CREATE TABLE dbo.npcinfo(nindex int IDENTITY(1,1) NOT NULL PRIMARY KEY,
propid int NOT NULL,k_name char(16) NOT NULL,e_name char(16) NOT NULL,level int NOT NULL,
attribute int NOT NULL,norm_drop int NOT NULL,spec_drop int NOT NULL,Normal_YN int NOT NULL);
CREATE TABLE dbo.BossQuest(npcpropid int NOT NULL,map int NOT NULL,npc_cnt int NOT NULL);