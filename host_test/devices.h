#pragma once
// The devices of the tests, saved in this order after fresh(): ids 1, 2, 3. Only presets as codes: the same in every build.
#define DEV_REMOTE "{\"kind\":\"remote\",\"name\":\"TV \\\"1\\\"\",\"tpl\":\"tv\",\"keys\":[{\"k\":\"power\",\"preset\":1},{\"k\":\"vol_up\",\"preset\":2}," \
                   "{\"k\":\"c1\",\"name\":\"Netflix\",\"ic\":\"star\",\"preset\":3}]}"
#define DEV_AC "{\"kind\":\"ac\",\"name\":\"Bedroom\",\"roomTopic\":\"zigbee2mqtt/bedroom\",\"roomTpl\":\"{{ value_json.temperature }}\"," \
               "\"keys\":[{\"k\":\"off\",\"preset\":4},{\"k\":\"cool/22/auto/-\",\"preset\":5},{\"k\":\"cool/26/auto/-\",\"preset\":6},{\"k\":\"heat/22/low/-\",\"preset\":7}]}"
#define DEV_FAN "{\"kind\":\"fan\",\"name\":\"Fan\",\"keys\":[{\"k\":\"off\",\"preset\":8},{\"k\":\"s1\",\"preset\":9},{\"k\":\"s2\",\"preset\":10}," \
                "{\"k\":\"s3\",\"preset\":11},{\"k\":\"osc\",\"preset\":12}]}"
#define DEV_LIST "[{\"id\":1,\"kind\":\"remote\",\"name\":\"TV \\\"1\\\"\",\"keys\":[\"power\",\"vol_up\",\"c1\"]},{\"id\":2,\"kind\":\"ac\",\"name\":\"Bedroom\"}," \
                 "{\"id\":3,\"kind\":\"fan\",\"name\":\"Fan\",\"keys\":[\"off\",\"s1\",\"s2\",\"s3\",\"osc\"]}]"
// states of a new device: off, first mode after off, lowest temperature, first fan and swing; fan: speed 1
#define DEV_AC_STATE "{\"mode\":\"off\",\"last\":\"cool\",\"temp\":22,\"fan\":\"auto\"}"
#define DEV_FAN_STATE "{\"on\":false,\"speed\":1,\"osc\":false}"
