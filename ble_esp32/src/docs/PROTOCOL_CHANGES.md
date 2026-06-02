Interaction Protocol Change Notes:

- Previously the host sent:

ts,angle1,angle2,angle3,angle4,angle5,angle6[,dynamic_limit]

For example:

1234567890,225,225,225,225,225,225

- Now the host sends:

ts,height1,height2,height3,height4,height5,height6[,dynamic_limit]

For example:

1234567890,180,180,180,180,180,180

where each `height` is in the range:

0 ~ 254

`-1` still means ignore that motor.

Reported JSON change:

- Previously:

{"motor":"DC","id":1,"status":"arrived","pos":225.00}

- Now:

{"motor":"DC","id":1,"status":"arrived","height":180}

Mapping:

height = 0    -> internal angle 180°

height = 254  -> internal angle 270°

intermediate values -> mapped along a sin/asin curve
