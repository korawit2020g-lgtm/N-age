INSERT dbo.npcinfo(propid,k_name,e_name,level,attribute,norm_drop,spec_drop,Normal_YN) VALUES(103,'AliasA','AliasA',1,0,257,0,1);
INSERT dbo.npcinfo(propid,k_name,e_name,level,attribute,norm_drop,spec_drop,Normal_YN) VALUES(104,'AliasNeg','AliasNeg',1,0,-255,0,1);
UPDATE dbo.npcinfo SET norm_drop=258 WHERE propid=900;